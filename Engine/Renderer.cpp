#include "Renderer.h"
#include "Model.h"

#include <cassert>
#include <cmath>
#include <cstring>
#include <functional>
#include <numeric>

#include <DirectXMath.h>
#include <DirectXTex.h>
#include <d3dcompiler.h>
#include <d3dx12.h>

#pragma comment(lib, "d3dcompiler.lib")

using Microsoft::WRL::ComPtr;
using namespace DirectX;

namespace Engine {

// シングルトン実体定義
Renderer* Renderer::instance_ = nullptr;

static uint32_t AlignUp(uint32_t v, uint32_t a) { return (v + (a - 1)) & ~(a - 1); }

uint32_t Renderer::UploadRing::Allocate(uint32_t bytes, uint32_t alignment) {
	const uint32_t aligned = AlignUp(offset, alignment);
	if (aligned + bytes > sizeBytes)
		return UINT32_MAX;
	offset = aligned + bytes;
	return aligned;
}

static Matrix4x4 XMToM4(const DirectX::XMMATRIX& xm) {
	Matrix4x4 out{};
	DirectX::XMStoreFloat4x4(reinterpret_cast<DirectX::XMFLOAT4X4*>(&out), xm);
	return out;
}

static XMMATRIX M4ToXM(const Matrix4x4& m) { return XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(&m)); }

Renderer::~Renderer() { Shutdown(); }

bool Renderer::Initialize(WindowDX* window) {
	instance_ = this;
	window_ = window;
	if (!window_)
		return false;

	dev_ = window_->Dev();
	list_ = window_->List();
	queue_ = window_->Queue();
	srvHeap_ = window_->SRV();
	srvInc_ = window_->SrvInc();

	if (!dev_ || !list_ || !queue_ || !srvHeap_)
		return false;

	viewport_.TopLeftX = 0.0f;
	viewport_.TopLeftY = 0.0f;
	viewport_.Width = (float)Engine::WindowDX::kW;
	viewport_.Height = (float)Engine::WindowDX::kH;
	viewport_.MinDepth = 0.0f;
	viewport_.MaxDepth = 1.0f;

	scissor_.left = 0;
	scissor_.top = 0;
	scissor_.right = (LONG)Engine::WindowDX::kW;
	scissor_.bottom = (LONG)Engine::WindowDX::kH;

	textures_.clear();
	meshes_.clear();
	textures_.push_back(Texture{});
	meshes_.push_back(Mesh{});

	for (uint32_t i = 0; i < kFrameCount; ++i) {
		upload_[i].sizeBytes = 8 * 1024 * 1024;
		CD3DX12_HEAP_PROPERTIES heap(D3D12_HEAP_TYPE_UPLOAD);
		CD3DX12_RESOURCE_DESC desc = CD3DX12_RESOURCE_DESC::Buffer(upload_[i].sizeBytes);

		if (FAILED(dev_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&upload_[i].buffer)))) {
			return false;
		}
		if (FAILED(upload_[i].buffer->Map(0, nullptr, (void**)&upload_[i].mapped))) {
			return false;
		}
		upload_[i].offset = 0;
	}

	lightCB_.ambientColor = Vector3{0.1f, 0.1f, 0.1f};

	if (!InitPipelines())
		return false;

	ppEnabled_ = true;

	return true;
}

void Renderer::Shutdown() {
	WaitGPU();
	instance_ = nullptr;

	for (uint32_t i = 0; i < kFrameCount; ++i) {
		if (upload_[i].buffer)
			upload_[i].buffer->Unmap(0, nullptr);
		upload_[i] = UploadRing{};
	}

	rootSig3D_.Reset();
	pso3D_.Reset();
	rootSig2D_.Reset();
	pso2D_.Reset();

	psoPP_.Reset();
	rootSigPP_.Reset();
	ppSceneColor_.Reset();
	ppRtvHeap_.Reset();
	ppSrvGpu_ = {};
	ppRtv_ = {};
	ppSceneState_ = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
	ppEnabled_ = true;
	ppParams_ = PostProcessParams{};

	meshes_.clear();
	textures_.clear();
	textureCache_.clear();
	meshCache_.clear();

	window_ = nullptr;
	dev_ = nullptr;
	list_ = nullptr;
	queue_ = nullptr;
	srvHeap_ = nullptr;
	srvInc_ = 0;
	srvCursor_ = 10;

	cbFrameAddr_ = 0;
	cbLightAddr_ = 0;
}

void Renderer::WaitGPU() {
	if (window_)
		window_->WaitIdle();
}

void Renderer::BeginFrame(const float clearColorRGBA[4]) {
	ID3D12DescriptorHeap* heaps[] = {srvHeap_};
	list_->SetDescriptorHeaps(1, heaps);

	const uint32_t fi = window_->FrameIndex();
	upload_[fi].Reset();

	// CBFrame(b0)
	{
		const uint32_t off = upload_[fi].Allocate(sizeof(CBFrame), 256);
		if (off != UINT32_MAX) {
			std::memcpy(upload_[fi].mapped + off, &cbFrame_, sizeof(CBFrame));
			cbFrameAddr_ = upload_[fi].buffer->GetGPUVirtualAddress() + off;
		}
	}

	// LightCB(b2)
	{
		const uint32_t off = upload_[fi].Allocate(sizeof(LightCB), 256);
		if (off != UINT32_MAX) {
			std::memcpy(upload_[fi].mapped + off, &lightCB_, sizeof(LightCB));
			cbLightAddr_ = upload_[fi].buffer->GetGPUVirtualAddress() + off;
		}
	}

	if (!ppEnabled_ || !ppSceneColor_) {
		auto rtv = window_->GetCurrentRTV();
		auto dsv = window_->DSV_CPU(0);
		list_->OMSetRenderTargets(1, &rtv, FALSE, &dsv);
		list_->ClearRenderTargetView(rtv, clearColorRGBA, 0, nullptr);
		list_->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);
		list_->RSSetViewports(1, &viewport_);
		list_->RSSetScissorRects(1, &scissor_);
		return;
	}

	if (ppSceneState_ != D3D12_RESOURCE_STATE_RENDER_TARGET) {
		auto b = CD3DX12_RESOURCE_BARRIER::Transition(ppSceneColor_.Get(), ppSceneState_, D3D12_RESOURCE_STATE_RENDER_TARGET);
		list_->ResourceBarrier(1, &b);
		ppSceneState_ = D3D12_RESOURCE_STATE_RENDER_TARGET;
	}

	auto rtv = ppRtv_;
	auto dsv = window_->DSV_CPU(0);
	list_->OMSetRenderTargets(1, &rtv, FALSE, &dsv);
	list_->ClearRenderTargetView(rtv, clearColorRGBA, 0, nullptr);
	list_->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);
	list_->RSSetViewports(1, &viewport_);
	list_->RSSetScissorRects(1, &scissor_);
}

void Renderer::EndFrame() {
	if (!ppEnabled_ || !ppSceneColor_) {
		return;
	}

	if (ppSceneState_ != D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE) {
		auto b = CD3DX12_RESOURCE_BARRIER::Transition(ppSceneColor_.Get(), ppSceneState_, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
		list_->ResourceBarrier(1, &b);
		ppSceneState_ = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
	}

	ID3D12Resource* backBuffer = window_->GetCurrentBackBufferResource();
	auto barrier = CD3DX12_RESOURCE_BARRIER::Transition(backBuffer, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
	list_->ResourceBarrier(1, &barrier);

	auto rtv = window_->GetCurrentRTV();
	list_->OMSetRenderTargets(1, &rtv, FALSE, nullptr);

	list_->SetPipelineState(psoPP_.Get());
	list_->SetGraphicsRootSignature(rootSigPP_.Get());

	list_->RSSetViewports(1, &viewport_);
	list_->RSSetScissorRects(1, &scissor_);

	ID3D12DescriptorHeap* heaps[] = {srvHeap_};
	list_->SetDescriptorHeaps(1, heaps);

	ppParams_.time += 1.0f / 60.0f;

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324)
#endif
	struct alignas(256) CBPost {
		float time;
		float noiseStrength;
		float distortion;
		float chromaShift;
		float vignette;
		float scanline;
		float san;
		float pad0;
		float pad[56];
	};
#ifdef _MSC_VER
#pragma warning(pop)
#endif

	CBPost cb{};
	cb.time = ppParams_.time;
	cb.noiseStrength = ppParams_.noiseStrength;
	cb.distortion = ppParams_.distortion;
	cb.chromaShift = ppParams_.chromaShift;
	cb.vignette = ppParams_.vignette;
	cb.scanline = ppParams_.scanline;
	cb.san = ppParams_.san;

	const uint32_t fi = window_->FrameIndex();
	const uint32_t off = upload_[fi].Allocate(sizeof(CBPost), 256);
	if (off != UINT32_MAX) {
		std::memcpy(upload_[fi].mapped + off, &cb, sizeof(CBPost));
		list_->SetGraphicsRootConstantBufferView(0, upload_[fi].buffer->GetGPUVirtualAddress() + off);
	}

	list_->SetGraphicsRootDescriptorTable(1, ppSrvGpu_);
	list_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	list_->DrawInstanced(3, 1, 0, 0);
}

void Renderer::SetCamera(const Camera& camera) {
	cbFrame_.view = XMToM4(camera.View());
	cbFrame_.proj = XMToM4(camera.Proj());
	cbFrame_.viewProj = Matrix4x4::Multiply(cbFrame_.view, cbFrame_.proj);

	auto p = camera.Position();
	cbFrame_.cameraPos = Vector3{p.x, p.y, p.z};
}

uint32_t Renderer::AllocateSrvIndex() { return srvCursor_++; }

static void ConvertNode(const Engine::Node& src, Renderer::Node& dst) {
	dst.name = src.name;
	dst.localMatrix = src.localMatrix;
	dst.defaultMatrix = src.localMatrix;
	dst.subMeshIndices = src.meshIndices;
	dst.children.resize(src.children.size());
	for (size_t i = 0; i < src.children.size(); ++i) {
		ConvertNode(src.children[i], dst.children[i]);
	}
}

template<typename T> static int FindKey(float time, const std::vector<Engine::Keyframe<T>>& keys) {
	for (size_t i = 0; i < keys.size() - 1; i++) {
		if (time < keys[i + 1].time)
			return (int)i;
	}
	return (int)keys.size() - 1;
}

static Vector3 InterpolatePos(float time, const std::vector<Engine::Keyframe<XMFLOAT3>>& keys) {
	if (keys.empty())
		return {0, 0, 0};
	if (keys.size() == 1)
		return {keys[0].value.x, keys[0].value.y, keys[0].value.z};
	int p0 = FindKey(time, keys);
	int p1 = p0 + 1;
	float t0 = keys[p0].time;
	float t1 = keys[p1].time;
	float factor = (time - t0) / (t1 - t0);
	XMVECTOR v0 = XMLoadFloat3(&keys[p0].value);
	XMVECTOR v1 = XMLoadFloat3(&keys[p1].value);
	XMVECTOR out = XMVectorLerp(v0, v1, factor);
	XMFLOAT3 res;
	XMStoreFloat3(&res, out);
	return {res.x, res.y, res.z};
}

static Vector4 InterpolateRot(float time, const std::vector<Engine::Keyframe<XMFLOAT4>>& keys) {
	if (keys.empty())
		return {0, 0, 0, 1};
	if (keys.size() == 1)
		return {keys[0].value.x, keys[0].value.y, keys[0].value.z, keys[0].value.w};
	int p0 = FindKey(time, keys);
	int p1 = p0 + 1;
	float t0 = keys[p0].time;
	float t1 = keys[p1].time;
	float factor = (time - t0) / (t1 - t0);
	XMVECTOR v0 = XMLoadFloat4(&keys[p0].value);
	XMVECTOR v1 = XMLoadFloat4(&keys[p1].value);
	XMVECTOR out = XMQuaternionSlerp(v0, v1, factor);
	XMFLOAT4 res;
	XMStoreFloat4(&res, out);
	return {res.x, res.y, res.z, res.w};
}

static Vector3 InterpolateScale(float time, const std::vector<Engine::Keyframe<XMFLOAT3>>& keys) {
	if (keys.empty())
		return {1, 1, 1};
	if (keys.size() == 1)
		return {keys[0].value.x, keys[0].value.y, keys[0].value.z};
	int p0 = FindKey(time, keys);
	int p1 = p0 + 1;
	float t0 = keys[p0].time;
	float t1 = keys[p1].time;
	float factor = (time - t0) / (t1 - t0);
	XMVECTOR v0 = XMLoadFloat3(&keys[p0].value);
	XMVECTOR v1 = XMLoadFloat3(&keys[p1].value);
	XMVECTOR out = XMVectorLerp(v0, v1, factor);
	XMFLOAT3 res;
	XMStoreFloat3(&res, out);
	return {res.x, res.y, res.z};
}

void Renderer::UpdateNodeRecursive(Node& node, const Matrix4x4& parentMat, const Engine::Animation& anim, float time) {
	auto it = anim.nodeAnimations.find(node.name);
	if (it != anim.nodeAnimations.end()) {
		const auto& channel = it->second;
		Vector3 S = {1, 1, 1};
		Vector4 R = {0, 0, 0, 1};
		Vector3 T = {0, 0, 0};

		if (!channel.scales.empty())
			S = InterpolateScale(time, channel.scales);
		if (!channel.rotations.empty())
			R = InterpolateRot(time, channel.rotations);
		if (!channel.translations.empty())
			T = InterpolatePos(time, channel.translations);

		Matrix4x4 matS = Matrix4x4::MakeScale(S);
		Matrix4x4 matR = Matrix4x4::MakeRotateQuaternion(R);
		Matrix4x4 matT = Matrix4x4::MakeTranslate(T);

		node.localMatrix = Matrix4x4::Multiply(matS, Matrix4x4::Multiply(matR, matT));
	}

	node.globalMatrix = Matrix4x4::Multiply(node.localMatrix, parentMat);

	for (auto& child : node.children) {
		UpdateNodeRecursive(child, node.globalMatrix, anim, time);
	}
}

void Renderer::UpdateModelAnimation(MeshHandle meshHandle, float time, bool loop, int animIndex) {
	if (meshHandle == 0 || meshHandle >= meshes_.size())
		return;
	auto& mesh = meshes_[meshHandle];
	if (mesh.animations.empty())
		return;

	if (animIndex < 0)
		animIndex = 0;
	if (animIndex >= (int)mesh.animations.size())
		animIndex = 0;

	const auto& anim = mesh.animations[animIndex];

	float duration = anim.duration;
	float ticksPerSec = (anim.ticksPerSecond != 0.0f) ? anim.ticksPerSecond : 1.0f;

	float timeInTicks = time * ticksPerSec;

	if (loop && duration > 0) {
		timeInTicks = fmod(timeInTicks, duration);
	} else if (timeInTicks > duration) {
		timeInTicks = duration;
	}

	UpdateNodeRecursive(mesh.rootNode, Matrix4x4::Identity(), anim, timeInTicks);
	ComputeBoneMatrices(mesh, mesh.rootNode);
}

void Renderer::ComputeBoneMatrices(Mesh& mesh, const Node& node) {
	auto it = mesh.boneMapping.find(node.name);
	if (it != mesh.boneMapping.end()) {
		int boneIndex = it->second;
		mesh.boneCBData.bones[boneIndex] = Matrix4x4::Multiply(mesh.bones[boneIndex].offsetMatrix, node.globalMatrix);
	}
	for (const auto& child : node.children) {
		ComputeBoneMatrices(mesh, child);
	}
}

Renderer::TextureHandle Renderer::LoadTexture2D(const std::string& filePath, bool sRGB) {
	if (filePath.empty())
		return 0;
	auto it = textureCache_.find(filePath);
	if (it != textureCache_.end())
		return it->second;

	DirectX::ScratchImage img;
	std::wstring wpath(filePath.begin(), filePath.end());
	HRESULT hr = DirectX::LoadFromWICFile(wpath.c_str(), DirectX::WIC_FLAGS_NONE, nullptr, img);
	if (FAILED(hr))
		return 0;

	const DirectX::Image* src = img.GetImage(0, 0, 0);
	if (!src)
		return 0;

	DirectX::ScratchImage conv;
	if (src->format != DXGI_FORMAT_R8G8B8A8_UNORM && src->format != DXGI_FORMAT_R8G8B8A8_UNORM_SRGB) {
		hr = DirectX::Convert(*src, DXGI_FORMAT_R8G8B8A8_UNORM, DirectX::TEX_FILTER_DEFAULT, DirectX::TEX_THRESHOLD_DEFAULT, conv);
		if (FAILED(hr))
			return 0;
		src = conv.GetImage(0, 0, 0);
		if (!src)
			return 0;
	}
	const DXGI_FORMAT fmt = sRGB ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM;
	ComPtr<ID3D12Resource> tex;
	{
		CD3DX12_HEAP_PROPERTIES heapDefault(D3D12_HEAP_TYPE_DEFAULT);
		CD3DX12_RESOURCE_DESC texDesc = CD3DX12_RESOURCE_DESC::Tex2D(fmt, (UINT64)src->width, (UINT)src->height, 1, 1);
		dev_->CreateCommittedResource(&heapDefault, D3D12_HEAP_FLAG_NONE, &texDesc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&tex));
	}
	ComPtr<ID3D12Resource> upload;
	UINT64 uploadSize = 0;
	{
		D3D12_RESOURCE_DESC desc = tex->GetDesc();
		dev_->GetCopyableFootprints(&desc, 0, 1, 0, nullptr, nullptr, nullptr, &uploadSize);
		CD3DX12_HEAP_PROPERTIES heapUpload(D3D12_HEAP_TYPE_UPLOAD);
		CD3DX12_RESOURCE_DESC upDesc = CD3DX12_RESOURCE_DESC::Buffer(uploadSize);
		dev_->CreateCommittedResource(&heapUpload, D3D12_HEAP_FLAG_NONE, &upDesc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&upload));
	}
	{
		ComPtr<ID3D12CommandAllocator> alloc;
		ComPtr<ID3D12GraphicsCommandList> cl;
		dev_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc));
		dev_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), nullptr, IID_PPV_ARGS(&cl));
		D3D12_SUBRESOURCE_DATA sub{};
		sub.pData = src->pixels;
		sub.RowPitch = (LONG_PTR)src->rowPitch;
		sub.SlicePitch = (LONG_PTR)src->slicePitch;
		UpdateSubresources(cl.Get(), tex.Get(), upload.Get(), 0, 0, 1, &sub);
		auto barrier = CD3DX12_RESOURCE_BARRIER::Transition(tex.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
		cl->ResourceBarrier(1, &barrier);
		cl->Close();
		ID3D12CommandList* lists[] = {cl.Get()};
		queue_->ExecuteCommandLists(1, lists);

		// ★修正: Fence作成
		static ComPtr<ID3D12Fence> fence;
		static HANDLE fenceEvent = nullptr;
		static UINT64 fenceValue = 0;
		if (!fence) {
			dev_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));
			// ★修正: fenceEventを作成し、NULLチェックを行う
			fenceEvent = CreateEvent(nullptr, FALSE, FALSE, nullptr);
			if (!fenceEvent) {
				// エラーハンドリング (ここでは簡易的にreturn)
				return 0;
			}
		}
		fenceValue++;
		queue_->Signal(fence.Get(), fenceValue);
		if (fence->GetCompletedValue() < fenceValue) {
			fence->SetEventOnCompletion(fenceValue, fenceEvent);
			// ★修正: fenceEventが有効な場合のみWaitする (C6387対応)
			if (fenceEvent) {
				WaitForSingleObject(fenceEvent, INFINITE);
			}
		}
	}
	const uint32_t idx = AllocateSrvIndex();
	D3D12_CPU_DESCRIPTOR_HANDLE cpu = window_->SRV_CPU((int)idx);
	D3D12_GPU_DESCRIPTOR_HANDLE gpu = window_->SRV_GPU((int)idx);
	D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
	srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
	srv.Format = fmt;
	srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
	srv.Texture2D.MipLevels = 1;
	dev_->CreateShaderResourceView(tex.Get(), &srv, cpu);
	Texture t{};
	t.res = tex;
	t.srvCpu = cpu;
	t.srvGpu = gpu;
	TextureHandle handle = (TextureHandle)textures_.size();
	textures_.push_back(t);
	textureCache_[filePath] = handle;
	return handle;
}

Renderer::MeshHandle Renderer::LoadObjMesh(const std::string& objFilePath) {
	if (objFilePath.empty())
		return 0;
	auto it = meshCache_.find(objFilePath);
	if (it != meshCache_.end())
		return it->second;

	std::string dir, file;
	size_t p = objFilePath.find_last_of("/\\");
	if (p == std::string::npos) {
		dir = ".";
		file = objFilePath;
	} else {
		dir = objFilePath.substr(0, p);
		file = objFilePath.substr(p + 1);
	}

	Engine::ModelData md = Engine::Model::LoadModelFile(dir, file);
	if (md.meshes.empty())
		return 0;

	Mesh mesh{};
	// ボーン有無チェック
	bool hasBones = !md.bones.empty();

	for (const auto& srcMesh : md.meshes) {
		SubMesh sm{};
		sm.materialIndex = srcMesh.materialIndex;
		sm.indexCount = (uint32_t)srcMesh.indices.size();
		sm.isSkinned = hasBones;
		// UVスケール初期化
		sm.uvScale = {1.0f, 1.0f};

		// マテリアルからサンプラー設定 (Wrap/Clamp) をコピー
		if (srcMesh.materialIndex >= 0 && srcMesh.materialIndex < (int)md.materials.size()) {
			sm.addressMode = md.materials[srcMesh.materialIndex].addressMode;
		}

		struct V3D {
			float p[3];
			float n[3];
			float u[2];
			float c[4];
			float w[4];
			int32_t i[4];
		};
		std::vector<V3D> verts;
		verts.reserve(srcMesh.vertices.size());
		for (const auto& v : srcMesh.vertices) {
			V3D vd;
			vd.p[0] = v.position.x;
			vd.p[1] = v.position.y;
			vd.p[2] = v.position.z;
			vd.n[0] = v.normal.x;
			vd.n[1] = v.normal.y;
			vd.n[2] = v.normal.z;
			vd.u[0] = v.texcoord.x;
			vd.u[1] = v.texcoord.y;
			vd.c[0] = v.color.x;
			vd.c[1] = v.color.y;
			vd.c[2] = v.color.z;
			vd.c[3] = v.color.w;

			// ウェイトとインデックスのコピー
			for (int k = 0; k < 4; ++k) {
				vd.w[k] = v.weights[k];
				vd.i[k] = v.boneIndices[k];
			}
			verts.push_back(vd);
		}
		const UINT vbBytes = (UINT)(sizeof(V3D) * verts.size());
		D3D12_HEAP_PROPERTIES heap{};
		heap.Type = D3D12_HEAP_TYPE_UPLOAD;
		D3D12_RESOURCE_DESC desc{};
		desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
		desc.Width = vbBytes;
		desc.Height = 1;
		desc.DepthOrArraySize = 1;
		desc.MipLevels = 1;
		desc.SampleDesc.Count = 1;
		desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
		dev_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&sm.vb));
		void* map = nullptr;
		sm.vb->Map(0, nullptr, &map);
		std::memcpy(map, verts.data(), vbBytes);
		sm.vb->Unmap(0, nullptr);
		sm.vbView.BufferLocation = sm.vb->GetGPUVirtualAddress();
		sm.vbView.SizeInBytes = vbBytes;
		sm.vbView.StrideInBytes = sizeof(V3D);

		const UINT ibBytes = (UINT)(sizeof(uint32_t) * srcMesh.indices.size());
		desc.Width = ibBytes;
		dev_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&sm.ib));
		sm.ib->Map(0, nullptr, &map);
		std::memcpy(map, srcMesh.indices.data(), ibBytes);
		sm.ib->Unmap(0, nullptr);
		sm.ibView.BufferLocation = sm.ib->GetGPUVirtualAddress();
		sm.ibView.SizeInBytes = ibBytes;
		sm.ibView.Format = DXGI_FORMAT_R32_UINT;

		mesh.subMeshes.push_back(sm);
	}

	ConvertNode(md.rootNode, mesh.rootNode);
	mesh.animations = md.animations;

	// ボーン情報コピー
	mesh.bones = md.bones;
	mesh.boneMapping = md.boneMapping;

	const MeshHandle handle = (MeshHandle)meshes_.size();
	meshes_.push_back(mesh);
	meshCache_[objFilePath] = handle;
	return handle;
}

// デバッグ表示用のスケルトン描画
void Renderer::DrawSkeleton(MeshHandle meshH, const Transform& transform) {
	if (meshH == 0 || meshH >= meshes_.size())
		return;
	const auto& mesh = meshes_[meshH];
	Matrix4x4 worldMat = transform.ToMatrix();

	// 再帰ラムダでノード位置を描画
	std::function<void(const Node&)> drawNode = [&](const Node& node) {
		Matrix4x4 currWorld = Matrix4x4::Multiply(node.globalMatrix, worldMat);
		Vector3 currPos = {currWorld.m[3][0], currWorld.m[3][1], currWorld.m[3][2]};

		// 関節位置に小さな白いCubeを表示 (MeshHandle=0はCubeと仮定)
		Transform jointTr;
		jointTr.translate = currPos;
		jointTr.scale = {0.05f, 0.05f, 0.05f};
		// DrawMeshを呼ぶ (再帰呼び出しを防ぐため、単純なCubeとして描画)
		// 注意: ここで呼ぶDrawMesh内でさらにDrawSkeletonを呼ばないように注意(呼び出し元で制御)
		// テクスチャは0番(Checker)などを仮指定
		DrawMesh(0, 0, jointTr, {1, 1, 1, 1});

		for (const auto& child : node.children) {
			drawNode(child);
		}
	};

	drawNode(mesh.rootNode);
}

void Renderer::DrawNodeRecursive(
    const Node& node, const Matrix4x4& parentMat, const Mesh& mesh, TextureHandle texH, const Vector4& mulColor, D3D12_GPU_VIRTUAL_ADDRESS boneCBAddr, const Matrix4x4& objectWorldMat) {
	Matrix4x4 currentMat = Matrix4x4::Multiply(node.localMatrix, parentMat);
	const uint32_t fi = window_->FrameIndex();

	for (int idx : node.subMeshIndices) {
		if (idx < 0 || idx >= (int)mesh.subMeshes.size())
			continue;
		const auto& subMesh = mesh.subMeshes[idx];

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324)
#endif
		// CBObj に gUVScale を追加
		struct alignas(256) CBObj {
			Matrix4x4 world;
			Matrix4x4 worldInvT;
			float color[4];
			int isSkinned;
			int addressMode;
			Vector2 uvScale;
			// パディング調整不要 (4+4+8 = 16バイトでアラインメントOK)
		};
#ifdef _MSC_VER
#pragma warning(pop)
#endif
		CBObj cb{};

		// スキニング時はオブジェクト全体のワールド行列を使用し、頂点はボーンで変形させる
		if (subMesh.isSkinned) {
			cb.world = objectWorldMat;
			cb.isSkinned = 1;
		} else {
			cb.world = currentMat;
			cb.isSkinned = 0;
		}
		// サンプラーモード設定
		cb.addressMode = subMesh.addressMode;
		// UVスケール設定
		cb.uvScale = subMesh.uvScale;

		XMMATRIX xmWorld = M4ToXM(cb.world);
		XMVECTOR det;
		cb.worldInvT = XMToM4(XMMatrixTranspose(XMMatrixInverse(&det, xmWorld)));
		cb.color[0] = mulColor.x;
		cb.color[1] = mulColor.y;
		cb.color[2] = mulColor.z;
		cb.color[3] = mulColor.w;

		const uint32_t cbOff = upload_[fi].Allocate(sizeof(CBObj), 256);
		if (cbOff == UINT32_MAX)
			continue;
		std::memcpy(upload_[fi].mapped + cbOff, &cb, sizeof(CBObj));

		list_->SetGraphicsRootConstantBufferView(1, upload_[fi].buffer->GetGPUVirtualAddress() + cbOff);

		// ボーン定数バッファ (b3 -> Parameter[4])
		if (boneCBAddr != 0) {
			list_->SetGraphicsRootConstantBufferView(4, boneCBAddr);
		}

		list_->IASetVertexBuffers(0, 1, &subMesh.vbView);
		list_->IASetIndexBuffer(&subMesh.ibView);
		list_->SetGraphicsRootDescriptorTable(3, textures_[texH].srvGpu);
		list_->DrawIndexedInstanced(subMesh.indexCount, 1, 0, 0, 0);
	}

	for (const auto& child : node.children) {
		// スキニング時は currentMat は親子関係計算に使われるが、Draw時のWorldには影響させない
		DrawNodeRecursive(child, currentMat, mesh, texH, mulColor, boneCBAddr, objectWorldMat);
	}
}

void Renderer::DrawMesh(MeshHandle meshH, TextureHandle texH, const Transform& tr, const Vector4& mulColor) {
	if (meshH == 0 || texH == 0)
		return;
	if (meshH >= meshes_.size() || texH >= textures_.size())
		return;

	auto& mesh = meshes_[meshH];
	ID3D12DescriptorHeap* heaps[] = {srvHeap_};
	list_->SetDescriptorHeaps(1, heaps);
	list_->SetPipelineState(pso3D_.Get());
	list_->SetGraphicsRootSignature(rootSig3D_.Get());
	list_->RSSetViewports(1, &viewport_);
	list_->RSSetScissorRects(1, &scissor_);
	list_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	list_->SetGraphicsRootConstantBufferView(0, cbFrameAddr_);
	list_->SetGraphicsRootConstantBufferView(2, cbLightAddr_);

	// BoneCBのアップロード
	D3D12_GPU_VIRTUAL_ADDRESS boneCBAddr = 0;
	if (!mesh.bones.empty()) {
		const uint32_t fi = window_->FrameIndex();
		const uint32_t off = upload_[fi].Allocate(sizeof(BoneCB), 256);
		if (off != UINT32_MAX) {
			std::memcpy(upload_[fi].mapped + off, &mesh.boneCBData, sizeof(BoneCB));
			boneCBAddr = upload_[fi].buffer->GetGPUVirtualAddress() + off;
		}
	}

	// オブジェクトのWorld行列も渡す
	DrawNodeRecursive(mesh.rootNode, tr.ToMatrix(), mesh, texH, mulColor, boneCBAddr, tr.ToMatrix());
}

ComPtr<ID3DBlob> Renderer::CompileShader(const char* src, const char* entry, const char* target) {
	UINT flags = D3DCOMPILE_ENABLE_STRICTNESS;
#if defined(_DEBUG)
	flags |= D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#endif
	ComPtr<ID3DBlob> blob, err;
	HRESULT hr = D3DCompile(src, (UINT)std::strlen(src), nullptr, nullptr, nullptr, entry, target, flags, 0, &blob, &err);
	if (FAILED(hr)) {
		if (err)
			MessageBoxA(0, (char*)err->GetBufferPointer(), "Shader Error", 0);
		return nullptr;
	}
	return blob;
}
ComPtr<ID3DBlob> Renderer::CompileShaderFromFile(const wchar_t* filePath, const char* entry, const char* target) {
	UINT flags = D3DCOMPILE_ENABLE_STRICTNESS;
#if defined(_DEBUG)
	flags |= D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#endif
	ComPtr<ID3DBlob> blob, err;
	HRESULT hr = D3DCompileFromFile(filePath, nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, entry, target, flags, 0, &blob, &err);
	if (FAILED(hr)) {
		return nullptr;
	}
	return blob;
}

bool Renderer::InitPipelines() {
	{
		// Skinning & Sampler対応頂点シェーダー / ピクセルシェーダー
		// CBObj 定義に gUVScale を追加
		static const char* kVS3D = R"(
cbuffer CBFrame : register(b0) { row_major float4x4 gView; row_major float4x4 gProj; row_major float4x4 gViewProj; float3 gCamPos; float pad0; };
cbuffer CBObj   : register(b1) { row_major float4x4 gWorld; row_major float4x4 gWorldInvT; float4 gColor; int gIsSkinned; int gAddressMode; float2 gUVScale; };
cbuffer CBBone  : register(b3) { row_major float4x4 gBones[256]; };

struct VSIn { 
    float3 pos : POSITION; 
    float3 nrm : NORMAL; 
    float2 uv : TEXCOORD0; 
    float4 col : COLOR; 
    float4 weights : WEIGHTS; 
    int4 indices : INDICES;
};

struct VSOut { 
    float4 svpos : SV_POSITION; 
    float3 worldPos: TEXCOORD0; 
    float3 normal : TEXCOORD1; 
    float2 uv : TEXCOORD2; 
    float4 col : TEXCOORD3; 
};

VSOut main(VSIn v) { 
    VSOut o; 
    
    float4 localPos = float4(v.pos, 1.0f);
    float3 localNrm = v.nrm;

    // スキニング計算
    if (gIsSkinned) {
        matrix skinMat = 
            v.weights[0] * gBones[v.indices[0]] +
            v.weights[1] * gBones[v.indices[1]] +
            v.weights[2] * gBones[v.indices[2]] +
            v.weights[3] * gBones[v.indices[3]];
        
        localPos = mul(float4(v.pos, 1.0f), skinMat);
        localNrm = mul(v.nrm, (float3x3)skinMat);
    }

    float4 wp = mul(localPos, gWorld); 
    o.worldPos = wp.xyz; 
    o.normal = normalize(mul(localNrm, (float3x3)gWorldInvT)); 
    float4 vp = mul(wp, gView); 
    o.svpos = mul(vp, gProj); 
    o.uv = v.uv; 
    o.col = v.col; 
    return o; 
}
)";
		static const char* kPS3D = R"(
Texture2D gTex : register(t0); 
SamplerState gSmpWrap : register(s0);  // Wrap用
SamplerState gSmpClamp : register(s1); // Clamp用

cbuffer CBFrame : register(b0) { row_major float4x4 gView; row_major float4x4 gProj; row_major float4x4 gViewProj; float3 gCamPos; float pad0; };
// CBObj 定義に gUVScale を追加 (VSと一致させる)
cbuffer CBObj : register(b1) { row_major float4x4 gWorld; row_major float4x4 gWorldInvT; float4 gColor; int gIsSkinned; int gAddressMode; float2 gUVScale; };

struct DirLight { float3 dir; float pad0; float3 color; float pad1; uint enabled; float3 pad2; };
struct PointLight { float3 pos; float pad0; float3 color; float range; float3 atten; float pad1; uint enabled; float3 pad2; };
struct SpotLight { float3 pos; float pad0; float3 dir; float range; float3 color; float inner; float3 atten; float outer; uint enabled; float3 pad2; };
struct AreaLight { float3 pos; float pad0; float3 color; float range; float3 right; float halfWidth; float3 up; float halfHeight; float3 dir; float pad1; float3 atten; float pad2; uint enabled; float3 pad3; };

#define MAX_DIR 1
#define MAX_POINT 4
#define MAX_SPOT 4
#define MAX_AREA 4
cbuffer CBLight : register(b2) { float3 gAmbientColor; float padA0; DirLight gDir[MAX_DIR]; PointLight gPoint[MAX_POINT]; SpotLight gSpot[MAX_SPOT]; AreaLight gArea[MAX_AREA]; };

float GetAttenuation(float3 atten, float d) { return 1.0 / (atten.x + atten.y * d + atten.z * d * d); }
float3 BlinnPhong(float3 L, float3 V, float3 N, float3 C, float3 A) {
    float NdotL = max(dot(N, L), 0.0); float3 diff = A * C * NdotL;
    float3 H = normalize(L + V); float NdotH = max(dot(N, H), 0.0);
    float3 spec = C * pow(NdotH, 32.0) * 0.5; return diff + spec;
}
float3 CalcAreaLight(AreaLight L, float3 wPos, float3 N, float3 V, float3 A) {
	float3 Lvec = L.pos - wPos; float distPlane = dot(Lvec, L.dir); float3 planePoint = wPos + L.dir * distPlane; float3 dirFromCenter = planePoint - L.pos;
	float distRight = dot(dirFromCenter, L.right); float distUp = dot(dirFromCenter, L.up);
	float clampedRight = clamp(distRight, -L.halfWidth, L.halfWidth); float clampedUp = clamp(distUp, -L.halfHeight, L.halfHeight);
	float3 closest = L.pos + L.right * clampedRight + L.up * clampedUp;
	float3 lightDirVec = closest - wPos; float d = length(lightDirVec); if(d >= L.range) return float3(0,0,0);
	float3 lDir = normalize(lightDirVec); float att = GetAttenuation(L.atten, d);
	return BlinnPhong(lDir, V, N, L.color, A) * att;
}

struct VSOut { float4 svpos : SV_POSITION; float3 worldPos: TEXCOORD0; float3 normal : TEXCOORD1; float2 uv : TEXCOORD2; float4 col : TEXCOORD3; };

float4 main(VSOut v) : SV_TARGET {
    // UVスケール適用
    float2 scaledUV = v.uv * gUVScale;

    float4 texColor;
    if (gAddressMode == 1) {
        texColor = gTex.Sample(gSmpClamp, scaledUV); // Clamp
    } else {
        texColor = gTex.Sample(gSmpWrap, scaledUV);  // Wrap
    }

    float3 albedo = texColor.rgb * gColor.rgb * v.col.rgb; 
    float3 N = normalize(v.normal); float3 V = normalize(gCamPos - v.worldPos);
    float3 finalColor = albedo * gAmbientColor;
    for(int i=0; i<MAX_DIR; ++i) if(gDir[i].enabled) finalColor += BlinnPhong(normalize(-gDir[i].dir), V, N, gDir[i].color, albedo);
    for(int i=0; i<MAX_POINT; ++i) if(gPoint[i].enabled) { float3 Lv = gPoint[i].pos - v.worldPos; float d = length(Lv); if(d < gPoint[i].range) finalColor += BlinnPhong(normalize(Lv), V, N, gPoint[i].color, albedo) * GetAttenuation(gPoint[i].atten, d); }
    for(int i=0; i<MAX_SPOT; ++i) if(gSpot[i].enabled) { float3 Lv = gSpot[i].pos - v.worldPos; float d = length(Lv); if(d < gSpot[i].range) { float3 L = normalize(Lv); float c = dot(L, normalize(-gSpot[i].dir)); float s = smoothstep(gSpot[i].outer, gSpot[i].inner, c); finalColor += BlinnPhong(L, V, N, gSpot[i].color, albedo) * GetAttenuation(gSpot[i].atten, d) * s; } }
    for(int i=0; i<MAX_AREA; ++i) if(gArea[i].enabled) finalColor += CalcAreaLight(gArea[i], v.worldPos, N, V, albedo);
    return float4(finalColor, texColor.a * gColor.a * v.col.a);
}
)";
		auto vs = CompileShader(kVS3D, "main", "vs_5_0");
		auto ps = CompileShader(kPS3D, "main", "ps_5_0");
		if (!vs || !ps)
			return false;

		// Input Layout に WEIGHTS, INDICES を追加
		D3D12_INPUT_ELEMENT_DESC layout[] = {
		    {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT,    0, 0,  D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
		    {"NORMAL",   0, DXGI_FORMAT_R32G32B32_FLOAT,    0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
		    {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,       0, 24, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
		    {"COLOR",    0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 32, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
		    {"WEIGHTS",  0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 48, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
		    {"INDICES",  0, DXGI_FORMAT_R32G32B32A32_SINT,  0, 64, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
		};

		CD3DX12_DESCRIPTOR_RANGE rangeSRV;
		rangeSRV.Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0);

		// RootSignature に Bones(b3) を追加
		CD3DX12_ROOT_PARAMETER params[5]{};
		params[0].InitAsConstantBufferView(0);                                        // b0
		params[1].InitAsConstantBufferView(1);                                        // b1
		params[2].InitAsConstantBufferView(2);                                        // b2
		params[3].InitAsDescriptorTable(1, &rangeSRV, D3D12_SHADER_VISIBILITY_PIXEL); // t0
		params[4].InitAsConstantBufferView(3);                                        // b3 (Bones)

		// ★修正: C6001対策でゼロ初期化を行う ({})
		CD3DX12_STATIC_SAMPLER_DESC samplers[2]{};

		// s0: Wrap (繰り返し)
		samplers[0].Init(
		    0, // shaderRegister (s0)
		    D3D12_FILTER_MIN_MAG_MIP_LINEAR,
		    D3D12_TEXTURE_ADDRESS_MODE_WRAP, // U
		    D3D12_TEXTURE_ADDRESS_MODE_WRAP, // V
		    D3D12_TEXTURE_ADDRESS_MODE_WRAP  // W
		);

		// s1: Clamp (端の色を引き伸ばし)
		samplers[1].Init(
		    1, // shaderRegister (s1)
		    D3D12_FILTER_MIN_MAG_MIP_LINEAR,
		    D3D12_TEXTURE_ADDRESS_MODE_CLAMP, // U
		    D3D12_TEXTURE_ADDRESS_MODE_CLAMP, // V
		    D3D12_TEXTURE_ADDRESS_MODE_CLAMP  // W
		);

		CD3DX12_ROOT_SIGNATURE_DESC rsDesc;
		// samplers 配列を渡す (第3引数: 1 -> 2, 第4引数: &samp -> samplers)
		rsDesc.Init(_countof(params), params, 2, samplers, D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT);
		ComPtr<ID3DBlob> sig, err;
		D3D12SerializeRootSignature(&rsDesc, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err);
		dev_->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&rootSig3D_));
		D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
		pso.pRootSignature = rootSig3D_.Get();
		pso.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
		pso.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
		pso.InputLayout = {layout, _countof(layout)};
		pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
		pso.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
		pso.NumRenderTargets = 1;
		pso.SampleDesc.Count = 1;
		pso.SampleMask = UINT_MAX;
		pso.RasterizerState = CD3DX12_RASTERIZER_DESC(D3D12_DEFAULT);
		pso.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
		D3D12_BLEND_DESC blend = CD3DX12_BLEND_DESC(D3D12_DEFAULT);
		blend.RenderTarget[0].BlendEnable = TRUE;
		blend.RenderTarget[0].SrcBlend = D3D12_BLEND_SRC_ALPHA;
		blend.RenderTarget[0].DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
		blend.RenderTarget[0].BlendOp = D3D12_BLEND_OP_ADD;
		pso.BlendState = blend;
		pso.DepthStencilState = CD3DX12_DEPTH_STENCIL_DESC(D3D12_DEFAULT);
		pso.DSVFormat = DXGI_FORMAT_D32_FLOAT;
		dev_->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&pso3D_));
	}
	{
		static const char* kVS2D =
		    R"(cbuffer CBSprite : register(b0) { float4x4 gMVP; float4 gColor; }; struct VSIn { float2 pos : POSITION; float2 uv : TEXCOORD0; }; struct VSOut { float4 svpos : SV_POSITION; float2 uv : TEXCOORD0; }; VSOut main(VSIn v) { VSOut o; o.svpos = mul(float4(v.pos, 0, 1), gMVP); o.uv = v.uv; return o; })";
		static const char* kPS2D =
		    R"(Texture2D gTex : register(t0); SamplerState gSmp : register(s0); cbuffer CBSprite : register(b0) { float4x4 gMVP; float4 gColor; }; float4 main(float4 svpos:SV_POSITION, float2 uv:TEXCOORD0) : SV_TARGET { return gTex.Sample(gSmp, uv) * gColor; })";
		auto vs2d = CompileShader(kVS2D, "main", "vs_5_0");
		auto ps2d = CompileShader(kPS2D, "main", "ps_5_0");
		if (!vs2d || !ps2d)
			return false;

		CD3DX12_DESCRIPTOR_RANGE rangeSRV;
		rangeSRV.Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0);
		CD3DX12_ROOT_PARAMETER params[2]{};
		params[0].InitAsConstantBufferView(0);
		params[1].InitAsDescriptorTable(1, &rangeSRV, D3D12_SHADER_VISIBILITY_PIXEL);

		CD3DX12_STATIC_SAMPLER_DESC samp(0, D3D12_FILTER_MIN_MAG_MIP_LINEAR);
		CD3DX12_ROOT_SIGNATURE_DESC rsDesc;
		rsDesc.Init(_countof(params), params, 1, &samp, D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT);

		ComPtr<ID3DBlob> sig, err;
		D3D12SerializeRootSignature(&rsDesc, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err);
		dev_->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&rootSig2D_));

		D3D12_INPUT_ELEMENT_DESC layout[] = {
		    {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
		    {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 8, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
		};

		D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
		pso.pRootSignature = rootSig2D_.Get();
		pso.VS = {vs2d->GetBufferPointer(), vs2d->GetBufferSize()};
		pso.PS = {ps2d->GetBufferPointer(), ps2d->GetBufferSize()};
		pso.InputLayout = {layout, _countof(layout)};
		pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
		pso.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
		pso.NumRenderTargets = 1;
		pso.SampleDesc.Count = 1;
		pso.SampleMask = UINT_MAX;

		pso.RasterizerState = CD3DX12_RASTERIZER_DESC(D3D12_DEFAULT);
		auto blend = CD3DX12_BLEND_DESC(D3D12_DEFAULT);
		blend.RenderTarget[0].BlendEnable = TRUE;
		blend.RenderTarget[0].SrcBlend = D3D12_BLEND_SRC_ALPHA;
		blend.RenderTarget[0].DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
		blend.RenderTarget[0].BlendOp = D3D12_BLEND_OP_ADD;
		blend.RenderTarget[0].SrcBlendAlpha = D3D12_BLEND_ONE;
		blend.RenderTarget[0].DestBlendAlpha = D3D12_BLEND_ZERO;
		blend.RenderTarget[0].BlendOpAlpha = D3D12_BLEND_OP_ADD;
		blend.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
		pso.BlendState = blend;

		pso.DepthStencilState = CD3DX12_DEPTH_STENCIL_DESC(D3D12_DEFAULT);
		pso.DepthStencilState.DepthEnable = FALSE;
		pso.DSVFormat = DXGI_FORMAT_UNKNOWN;

		dev_->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&pso2D_));
	}
	// ★修正: LNK2019エラー修正のため、実装済みの InitPostProcess_ を確実に呼び出す
	InitPostProcess_();
	return true;
}

// ★追加: リンクエラー LNK2019 を解決するための関数実装
bool Renderer::InitPostProcess_() {
	{
		const UINT W = Engine::WindowDX::kW;
		const UINT H = Engine::WindowDX::kH;
		const DXGI_FORMAT fmt = DXGI_FORMAT_R8G8B8A8_UNORM;
		D3D12_RESOURCE_DESC rd{};
		rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
		rd.Width = W;
		rd.Height = H;
		rd.DepthOrArraySize = 1;
		rd.MipLevels = 1;
		rd.Format = fmt;
		rd.SampleDesc.Count = 1;
		rd.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
		rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
		D3D12_CLEAR_VALUE cv{};
		cv.Format = fmt;
		cv.Color[0] = 0.1f;
		cv.Color[1] = 0.25f;
		cv.Color[2] = 0.5f;
		cv.Color[3] = 1.0f;
		CD3DX12_HEAP_PROPERTIES heap(D3D12_HEAP_TYPE_DEFAULT);
		dev_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, &cv, IID_PPV_ARGS(&ppSceneColor_));
		ppSceneState_ = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
		D3D12_DESCRIPTOR_HEAP_DESC hd{};
		hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
		hd.NumDescriptors = 1;
		dev_->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&ppRtvHeap_));
		ppRtv_ = ppRtvHeap_->GetCPUDescriptorHandleForHeapStart();
		dev_->CreateRenderTargetView(ppSceneColor_.Get(), nullptr, ppRtv_);
		const uint32_t idx = AllocateSrvIndex();
		D3D12_CPU_DESCRIPTOR_HANDLE cpu = window_->SRV_CPU((int)idx);
		ppSrvGpu_ = window_->SRV_GPU((int)idx);
		D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
		srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
		srv.Format = fmt;
		srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
		srv.Texture2D.MipLevels = 1;
		dev_->CreateShaderResourceView(ppSceneColor_.Get(), &srv, cpu);
	}
	{
		static const char* kVSPP =
		    R"(struct VSOut { float4 svpos : SV_POSITION; float2 uv : TEXCOORD0; }; VSOut main(uint vid : SV_VertexID) { float2 p; if (vid == 0) p = float2(-1, -1); else if (vid == 1) p = float2(-1,  3); else p = float2( 3, -1); VSOut o; o.svpos = float4(p, 0, 1); o.uv = float2((p.x + 1) * 0.5, 1.0 - (p.y + 1) * 0.5); return o; })";
		static const char* kPSPP =
		    R"(Texture2D gScene : register(t0); SamplerState gSmp : register(s0); cbuffer CBPost : register(b0) { float gTime; float gNoiseStrength; float gDistortion; float gChromaShift; float gVignette; float gScanline; float2 pad; }; float hash(float2 p) { return frac(sin(dot(p, float2(12.9898,78.233))) * 43758.5453); } float4 main(float4 svpos:SV_POSITION, float2 uv:TEXCOORD0) : SV_TARGET { float wave = sin(uv.y * 900.0 + gTime * 12.0) * gDistortion; float2 uvd = uv + float2(wave, 0); float2 o = float2(gChromaShift, 0); float r = gScene.Sample(gSmp, uvd + o).r; float g = gScene.Sample(gSmp, uvd).g; float b = gScene.Sample(gSmp, uvd - o).b; float3 col = float3(r,g,b); float s = sin(uv.y * 900.0) * gScanline; col -= s.xxx; float n = (hash(uv * 1000.0 + gTime) - 0.5) * gNoiseStrength; col += n.xxx; float2 d = uv - 0.5; float v = 1.0 - dot(d,d) * (1.5 / max(gVignette, 0.001)); col *= saturate(v); return float4(col, 1); })";
		auto vs = CompileShader(kVSPP, "main", "vs_5_0");
		auto ps = CompileShaderFromFile(L"Resources/shaders/CRTPost.hlsl", "main", "ps_5_0");
		if (!ps)
			ps = CompileShader(kPSPP, "main", "ps_5_0");
		if (!vs || !ps)
			return false;

		CD3DX12_DESCRIPTOR_RANGE rangeSRV;
		rangeSRV.Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0);
		CD3DX12_ROOT_PARAMETER params[2]{};
		params[0].InitAsConstantBufferView(0);
		params[1].InitAsDescriptorTable(1, &rangeSRV, D3D12_SHADER_VISIBILITY_PIXEL);

		CD3DX12_STATIC_SAMPLER_DESC samp(0, D3D12_FILTER_MIN_MAG_MIP_LINEAR);
		CD3DX12_ROOT_SIGNATURE_DESC rsDesc;
		rsDesc.Init(_countof(params), params, 1, &samp, D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT);

		ComPtr<ID3DBlob> sig, err;
		D3D12SerializeRootSignature(&rsDesc, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err);
		dev_->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&rootSigPP_));

		D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
		pso.pRootSignature = rootSigPP_.Get();
		pso.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
		pso.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
		pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
		pso.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
		pso.NumRenderTargets = 1;
		pso.SampleDesc.Count = 1;
		pso.SampleMask = UINT_MAX;

		pso.RasterizerState = CD3DX12_RASTERIZER_DESC(D3D12_DEFAULT);
		auto blend = CD3DX12_BLEND_DESC(D3D12_DEFAULT);
		blend.RenderTarget[0].BlendEnable = TRUE;
		blend.RenderTarget[0].SrcBlend = D3D12_BLEND_SRC_ALPHA;
		blend.RenderTarget[0].DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
		blend.RenderTarget[0].BlendOp = D3D12_BLEND_OP_ADD;
		blend.RenderTarget[0].SrcBlendAlpha = D3D12_BLEND_ONE;
		blend.RenderTarget[0].DestBlendAlpha = D3D12_BLEND_ZERO;
		blend.RenderTarget[0].BlendOpAlpha = D3D12_BLEND_OP_ADD;
		blend.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
		pso.BlendState = blend;

		pso.DepthStencilState = CD3DX12_DEPTH_STENCIL_DESC(D3D12_DEFAULT);
		pso.DepthStencilState.DepthEnable = FALSE;
		pso.DSVFormat = DXGI_FORMAT_UNKNOWN;

		dev_->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&psoPP_));
	}
	return true;
}

void Renderer::DrawSprite(TextureHandle texH, const SpriteDesc& s) {
	if (texH == 0 || texH >= textures_.size())
		return;

	const float W = (float)Engine::WindowDX::kW;
	const float H = (float)Engine::WindowDX::kH;
	const uint32_t fi = window_->FrameIndex();

	ID3D12DescriptorHeap* heaps[] = {srvHeap_};
	list_->SetDescriptorHeaps(1, heaps);

	list_->SetPipelineState(pso2D_.Get());
	list_->SetGraphicsRootSignature(rootSig2D_.Get());

	list_->RSSetViewports(1, &viewport_);
	list_->RSSetScissorRects(1, &scissor_);

	list_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324)
#endif
	struct alignas(256) CBSprite {
		Matrix4x4 mvp;
		float color[4];
	};
#ifdef _MSC_VER
#pragma warning(pop)
#endif

	CBSprite cb{};
	cb.mvp = Matrix4x4::Identity();
	cb.color[0] = s.color.x;
	cb.color[1] = s.color.y;
	cb.color[2] = s.color.z;
	cb.color[3] = s.color.w;

	const uint32_t cbOff = upload_[fi].Allocate(sizeof(CBSprite), 256);
	if (cbOff == UINT32_MAX)
		return;

	std::memcpy(upload_[fi].mapped + cbOff, &cb, sizeof(CBSprite));
	list_->SetGraphicsRootConstantBufferView(0, upload_[fi].buffer->GetGPUVirtualAddress() + cbOff);

	auto ToNDCX = [&](float x) { return (x / W) * 2.0f - 1.0f; };
	auto ToNDCY = [&](float y) { return 1.0f - (y / H) * 2.0f; };

	const float cx = s.x + s.w * 0.5f;
	const float cy = s.y + s.h * 0.5f;

	struct V {
		float x, y;
		float u, v;
	};

	auto Rot = [&](float x, float y) {
		float px = x - cx;
		float py = y - cy;
		const float c = cosf(s.rotationRad);
		const float si = sinf(s.rotationRad);
		float rx = px * c - py * si;
		float ry = px * si + py * c;
		return std::pair<float, float>(cx + rx, cy + ry);
	};

	auto P = [&](float sx, float sy) {
		auto [rx, ry] = Rot(sx, sy);
		return std::pair<float, float>(ToNDCX(rx), ToNDCY(ry));
	};

	const float x0 = s.x;
	const float y0 = s.y;
	const float x1 = s.x + s.w;
	const float y1 = s.y + s.h;

	auto p00 = P(x0, y0);
	auto p10 = P(x1, y0);
	auto p01 = P(x0, y1);
	auto p11 = P(x1, y1);

	const float u0 = 0.0f, v0 = 0.0f;
	const float u1 = 1.0f, v1 = 1.0f;

	V vtx[6] = {
	    {p00.first, p00.second, u0, v0},
        {p10.first, p10.second, u1, v0},
        {p01.first, p01.second, u0, v1},

	    {p01.first, p01.second, u0, v1},
        {p10.first, p10.second, u1, v0},
        {p11.first, p11.second, u1, v1},
	};

	const uint32_t vbOff = upload_[fi].Allocate(sizeof(vtx), 16);
	if (vbOff == UINT32_MAX)
		return;

	std::memcpy(upload_[fi].mapped + vbOff, vtx, sizeof(vtx));

	D3D12_VERTEX_BUFFER_VIEW vbv{};
	vbv.BufferLocation = upload_[fi].buffer->GetGPUVirtualAddress() + vbOff;
	vbv.SizeInBytes = sizeof(vtx);
	vbv.StrideInBytes = sizeof(V);

	list_->IASetVertexBuffers(0, 1, &vbv);
	list_->SetGraphicsRootDescriptorTable(1, textures_[texH].srvGpu);
	list_->DrawInstanced(6, 1, 0, 0);
}

// 全サブメッシュの設定を一括変更する
void Renderer::SetMeshAddressMode(MeshHandle meshH, int mode) {
	if (meshH == 0 || meshH >= meshes_.size())
		return;
	for (auto& sm : meshes_[meshH].subMeshes) {
		sm.addressMode = mode;
	}
}

// 現在の設定を取得する（0番目のサブメッシュを代表とする）
int Renderer::GetMeshAddressMode(MeshHandle meshH) {
	if (meshH == 0 || meshH >= meshes_.size())
		return 0;
	if (meshes_[meshH].subMeshes.empty())
		return 0;
	return meshes_[meshH].subMeshes[0].addressMode;
}

// UVスケール一括設定
void Renderer::SetMeshUVScale(MeshHandle meshH, const Vector2& scale) {
	if (meshH == 0 || meshH >= meshes_.size())
		return;
	for (auto& sm : meshes_[meshH].subMeshes) {
		sm.uvScale = scale;
	}
}

// UVスケール取得
Vector2 Renderer::GetMeshUVScale(MeshHandle meshH) {
	if (meshH == 0 || meshH >= meshes_.size())
		return {1, 1};
	if (meshes_[meshH].subMeshes.empty())
		return {1, 1};
	return meshes_[meshH].subMeshes[0].uvScale;
}

} // namespace Engine