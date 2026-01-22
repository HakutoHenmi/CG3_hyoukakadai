// Engine/Renderer.cpp
#include "Renderer.h"
#include "Model.h"

#include <cassert>
#include <cmath>
#include <cstring>
#include <numeric>

#include <DirectXMath.h> // Matrix Inverse用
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

	// PostProcess
	if (!InitPostProcess_())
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

	// -----------------------------
	// ポストOFF：backbufferへ直接描く
	// -----------------------------
	if (!ppEnabled_ || !ppSceneColor_) {
		auto rtv = window_->GetCurrentRTV();
		auto dsv = window_->DSV_CPU(0);
		list_->OMSetRenderTargets(1, &rtv, FALSE, &dsv);

		// 引数のクリア色を使う
		list_->ClearRenderTargetView(rtv, clearColorRGBA, 0, nullptr);
		list_->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);

		list_->RSSetViewports(1, &viewport_);
		list_->RSSetScissorRects(1, &scissor_);
		return;
	}

	// -----------------------------
	// ポストON：offscreenへ描く
	// -----------------------------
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

	// RT -> PSR
	if (ppSceneState_ != D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE) {
		auto b = CD3DX12_RESOURCE_BARRIER::Transition(ppSceneColor_.Get(), ppSceneState_, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
		list_->ResourceBarrier(1, &b);
		ppSceneState_ = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
	}

	// BackBuffer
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

	// PostProcess CB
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
		float pad[8];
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
		const D3D12_GPU_VIRTUAL_ADDRESS cbAddr = upload_[fi].buffer->GetGPUVirtualAddress() + off;
		list_->SetGraphicsRootConstantBufferView(0, cbAddr);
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

ComPtr<ID3DBlob> Renderer::CompileShader(const char* src, const char* entry, const char* target) {
	UINT flags = D3DCOMPILE_ENABLE_STRICTNESS;
#if defined(_DEBUG)
	flags |= D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#endif

	ComPtr<ID3DBlob> blob, err;
	HRESULT hr = D3DCompile(src, (UINT)std::strlen(src), nullptr, nullptr, nullptr, entry, target, flags, 0, &blob, &err);

	if (FAILED(hr)) {
		if (err)
			::MessageBoxA(nullptr, (const char*)err->GetBufferPointer(), "HLSL Compile Error", MB_OK);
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
		if (err) {
			::MessageBoxA(nullptr, (const char*)err->GetBufferPointer(), "HLSL CompileFromFile Error", MB_OK);
		} else {
			::MessageBoxW(nullptr, filePath, L"HLSL CompileFromFile Error (no message)", MB_OK);
		}
		return nullptr;
	}
	return blob;
}

bool Renderer::InitPipelines() {
	{
		// --------------------------------------------------------
		// Vertex Shader (WorldInvTによる非均一スケール対応)
		// --------------------------------------------------------
		static const char* kVS3D = R"(
cbuffer CBFrame : register(b0) { 
    row_major float4x4 gView; 
    row_major float4x4 gProj; 
    row_major float4x4 gViewProj; 
    float3 gCamPos; 
    float pad0; 
};
cbuffer CBObj : register(b1) { 
    row_major float4x4 gWorld; 
    row_major float4x4 gWorldInvT; // 法線変換用（逆転置）
    float4 gColor; 
};

struct VSIn { float3 pos : POSITION; float3 nrm : NORMAL; float2 uv : TEXCOORD0; };
struct VSOut { float4 svpos : SV_POSITION; float3 worldPos: TEXCOORD0; float3 normal : TEXCOORD1; float2 uv : TEXCOORD2; };

VSOut main(VSIn v) { 
    VSOut o; 
    float4 wp = mul(float4(v.pos, 1), gWorld); 
    o.worldPos = wp.xyz; 
    // 法線は Worldの逆転置行列 で変換することで、非均一スケール時も直交性を保つ
    o.normal = normalize(mul(v.nrm, (float3x3)gWorldInvT)); 
    float4 vp = mul(wp, gView); 
    o.svpos = mul(vp, gProj); 
    o.uv = v.uv; 
    return o; 
}
)";

		// --------------------------------------------------------
		// Pixel Shader (パディング修正 & エリアライト対応)
		// --------------------------------------------------------
		static const char* kPS3D = R"(
Texture2D gTex : register(t0); 
SamplerState gSmp : register(s0);

cbuffer CBFrame : register(b0) { 
    row_major float4x4 gView; 
    row_major float4x4 gProj; 
    row_major float4x4 gViewProj; 
    float3 gCamPos; 
    float pad0; 
};
cbuffer CBObj : register(b1) { 
    row_major float4x4 gWorld; 
    row_major float4x4 gWorldInvT;
    float4 gColor; 
};

// ★重要: C++側の構造体定義と16byte境界パディングを完全に一致させる
// これがズレると enabled フラグなどが正しく読めずライトが点灯しない

struct DirLight { 
    float3 dir; float pad0; 
    float3 color; float pad1; 
    uint enabled; float3 pad2; 
};

struct PointLight { 
    float3 pos; float pad0; 
    float3 color; float range; 
    float3 atten; float pad1; // ★C++の_pad1に対応
    uint enabled; float3 pad2; 
};

struct SpotLight { 
    float3 pos; float pad0; 
    float3 dir; float range; 
    float3 color; float inner; 
    float3 atten; float outer; 
    uint enabled; float3 pad2; 
};

// ★エリアライト構造体 (Renderer.hと一致)
struct AreaLight {
    float3 pos; float pad0;
    float3 color; float range;
    float3 right; float halfWidth;
    float3 up; float halfHeight;
    float3 dir; float pad1;
    float3 atten; float pad2;
    uint enabled; float3 pad3;
};

#define MAX_DIR 1
#define MAX_POINT 4
#define MAX_SPOT 4
#define MAX_AREA 4

cbuffer CBLight : register(b2) { 
    float3 gAmbientColor; float padA0;
    DirLight gDirLights[MAX_DIR];
    PointLight gPointLights[MAX_POINT];
    SpotLight gSpotLights[MAX_SPOT];
    AreaLight gAreaLights[MAX_AREA];
};

float GetAttenuation(float3 atten, float d) { 
    return 1.0 / (atten.x + atten.y * d + atten.z * d * d); 
}

float3 BlinnPhong(float3 lightDir, float3 viewDir, float3 normal, float3 lightColor, float3 albedo) {
    // 拡散反射 (Diffuse)
    float NdotL = max(dot(normal, lightDir), 0.0);
    float3 diffuse = albedo * lightColor * NdotL;
    
    // 鏡面反射 (Specular) - 古典的Phong
    // reflect(入射, 法線) 関数を使用。入射ベクトルは光源から点へ向かう必要があるため -lightDir
    float3 reflectDir = reflect(-lightDir, normal);
    
    // 視線ベクトル(V) と 反射ベクトル(R) の内積
    float RdotV = max(dot(viewDir, reflectDir), 0.0);
    
    // 32.0 は光沢度 (Shininess)。反射ベクトル方式の場合、少し数値を下げないとハイライトが小さくなりすぎる場合があります
    float3 specular = lightColor * pow(RdotV, 32.0) * 0.5;
    
    return diffuse + specular;
}

// ★エリアライト計算: Representative Point Method (近似計算)
float3 CalcAreaLight(AreaLight L, float3 worldPos, float3 normal, float3 viewDir, float3 albedo) {
    // 1. 面上の点からライト中心へのベクトル
    float3 Lvec = L.pos - worldPos;
    
    // 2. ライト平面への投影
    float distPlane = dot(Lvec, L.dir); 
    float3 planePoint = worldPos + L.dir * distPlane; 
    float3 dirFromCenter = planePoint - L.pos;

    // 3. 矩形範囲内にクランプして「最も近い発光点」を求める
    float distRight = dot(dirFromCenter, L.right);
    float distUp = dot(dirFromCenter, L.up);
    float clampedRight = clamp(distRight, -L.halfWidth, L.halfWidth);
    float clampedUp = clamp(distUp, -L.halfHeight, L.halfHeight);
    float3 closestPoint = L.pos + L.right * clampedRight + L.up * clampedUp;

    // 4. その点からのポイントライトとして計算
    float3 lightDirVec = closestPoint - worldPos;
    float d = length(lightDirVec);
    
    if(d >= L.range) return float3(0,0,0);

    float3 lDir = normalize(lightDirVec);
    float att = GetAttenuation(L.atten, d);
    
    // 裏面からの光を抑制
    float NdotL = max(dot(normal, lDir), 0.0);
    
    // エリアライト自体の裏側からの光も抑制すべきだが簡易実装のため省略
    return BlinnPhong(lDir, viewDir, normal, L.color, albedo) * att;
}

float4 main(float4 svpos:SV_POSITION, float3 worldPos:TEXCOORD0, float3 normal:TEXCOORD1, float2 uv:TEXCOORD2) : SV_TARGET {
    float4 tex = gTex.Sample(gSmp, uv); 
    float3 albedo = tex.rgb * gColor.rgb; 
    float3 N = normalize(normal); 
    float3 V = normalize(gCamPos - worldPos);
    
    float3 finalColor = albedo * gAmbientColor;

    // Directional
    for(int i=0; i<MAX_DIR; ++i) {
        if(gDirLights[i].enabled) {
            float3 L = normalize(-gDirLights[i].dir);
            finalColor += BlinnPhong(L, V, N, gDirLights[i].color, albedo);
        }
    }
    // Point
    for(int i=0; i<MAX_POINT; ++i) {
        if(gPointLights[i].enabled) {
            float3 Lvec = gPointLights[i].pos - worldPos;
            float d = length(Lvec);
            if(d < gPointLights[i].range) {
                float att = GetAttenuation(gPointLights[i].atten, d);
                finalColor += BlinnPhong(normalize(Lvec), V, N, gPointLights[i].color, albedo) * att;
            }
        }
    }
    // Spot
    for(int i=0; i<MAX_SPOT; ++i) {
        if(gSpotLights[i].enabled) {
            float3 Lvec = gSpotLights[i].pos - worldPos;
            float d = length(Lvec);
            if(d < gSpotLights[i].range) {
                float3 L = normalize(Lvec);
                float cosAng = dot(L, normalize(-gSpotLights[i].dir));
                float spotFactor = smoothstep(gSpotLights[i].outer, gSpotLights[i].inner, cosAng);
                float att = GetAttenuation(gSpotLights[i].atten, d);
                finalColor += BlinnPhong(L, V, N, gSpotLights[i].color, albedo) * att * spotFactor;
            }
        }
    }
    // Area
    for(int i=0; i<MAX_AREA; ++i) {
        if(gAreaLights[i].enabled) {
            finalColor += CalcAreaLight(gAreaLights[i], worldPos, N, V, albedo);
        }
    }

    return float4(finalColor, tex.a * gColor.a);
}
)";
		auto vs3d = CompileShader(kVS3D, "main", "vs_5_0");
		auto ps3d = CompileShader(kPS3D, "main", "ps_5_0");
		if (!vs3d || !ps3d)
			return false;

		CD3DX12_DESCRIPTOR_RANGE rangeSRV;
		rangeSRV.Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0);
		CD3DX12_ROOT_PARAMETER params[4]{};
		params[0].InitAsConstantBufferView(0);
		params[1].InitAsConstantBufferView(1);
		params[2].InitAsConstantBufferView(2);
		params[3].InitAsDescriptorTable(1, &rangeSRV, D3D12_SHADER_VISIBILITY_PIXEL);
		CD3DX12_STATIC_SAMPLER_DESC samp(0, D3D12_FILTER_MIN_MAG_MIP_LINEAR);
		CD3DX12_ROOT_SIGNATURE_DESC rsDesc;
		rsDesc.Init(_countof(params), params, 1, &samp, D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT);
		ComPtr<ID3DBlob> sig, err;
		if (FAILED(D3D12SerializeRootSignature(&rsDesc, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err)))
			return false;
		if (FAILED(dev_->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&rootSig3D_))))
			return false;

		D3D12_INPUT_ELEMENT_DESC layout[] = {
		    {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0,  D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
		    {"NORMAL",   0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
		    {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,    0, 24, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
		};
		D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
		pso.pRootSignature = rootSig3D_.Get();
		pso.VS = {vs3d->GetBufferPointer(), vs3d->GetBufferSize()};
		pso.PS = {ps3d->GetBufferPointer(), ps3d->GetBufferSize()};
		pso.InputLayout = {layout, _countof(layout)};
		pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
		pso.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
		pso.NumRenderTargets = 1;
		pso.SampleDesc.Count = 1;
		pso.SampleMask = UINT_MAX;
		{
			auto rast = CD3DX12_RASTERIZER_DESC(D3D12_DEFAULT);
			rast.CullMode = D3D12_CULL_MODE_BACK;
			rast.FrontCounterClockwise = FALSE;
			pso.RasterizerState = rast;
		}
		pso.BlendState = CD3DX12_BLEND_DESC(D3D12_DEFAULT);
		pso.DepthStencilState = CD3DX12_DEPTH_STENCIL_DESC(D3D12_DEFAULT);
		pso.DSVFormat = DXGI_FORMAT_D32_FLOAT;
		if (FAILED(dev_->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&pso3D_))))
			return false;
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
		if (FAILED(D3D12SerializeRootSignature(&rsDesc, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err)))
			return false;
		if (FAILED(dev_->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&rootSig2D_))))
			return false;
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
		if (FAILED(dev_->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&pso2D_))))
			return false;
	}
	return true;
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

		hr = dev_->CreateCommittedResource(&heapDefault, D3D12_HEAP_FLAG_NONE, &texDesc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&tex));
		if (FAILED(hr))
			return 0;
	}

	ComPtr<ID3D12Resource> upload;
	UINT64 uploadSize = 0;
	{
		D3D12_RESOURCE_DESC texDesc = tex->GetDesc();
		dev_->GetCopyableFootprints(&texDesc, 0, 1, 0, nullptr, nullptr, nullptr, &uploadSize);

		CD3DX12_HEAP_PROPERTIES heapUpload(D3D12_HEAP_TYPE_UPLOAD);
		CD3DX12_RESOURCE_DESC upDesc = CD3DX12_RESOURCE_DESC::Buffer(uploadSize);

		hr = dev_->CreateCommittedResource(&heapUpload, D3D12_HEAP_FLAG_NONE, &upDesc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&upload));
		if (FAILED(hr))
			return 0;
	}

	{
		ComPtr<ID3D12CommandAllocator> alloc;
		ComPtr<ID3D12GraphicsCommandList> cl;

		hr = dev_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc));
		if (FAILED(hr))
			return 0;

		hr = dev_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), nullptr, IID_PPV_ARGS(&cl));
		if (FAILED(hr))
			return 0;

		D3D12_SUBRESOURCE_DATA sub{};
		sub.pData = src->pixels;
		sub.RowPitch = (LONG_PTR)src->rowPitch;
		sub.SlicePitch = (LONG_PTR)src->slicePitch;

		UpdateSubresources(cl.Get(), tex.Get(), upload.Get(), 0, 0, 1, &sub);

		auto barrier = CD3DX12_RESOURCE_BARRIER::Transition(tex.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
		cl->ResourceBarrier(1, &barrier);

		hr = cl->Close();
		if (FAILED(hr))
			return 0;

		ID3D12CommandList* lists[] = {cl.Get()};
		queue_->ExecuteCommandLists(1, lists);

		static ComPtr<ID3D12Fence> fence;
		static HANDLE fenceEvent = nullptr;
		static UINT64 fenceValue = 0;

		if (!fence) {
			hr = dev_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));
			if (FAILED(hr))
				return 0;
			fenceEvent = CreateEvent(nullptr, FALSE, FALSE, nullptr);
			if (!fenceEvent)
				return 0;
		}

		fenceValue++;
		hr = queue_->Signal(fence.Get(), fenceValue);
		if (FAILED(hr))
			return 0;

		if (fence->GetCompletedValue() < fenceValue) {
			hr = fence->SetEventOnCompletion(fenceValue, fenceEvent);
			if (FAILED(hr))
				return 0;
			WaitForSingleObject(fenceEvent, INFINITE);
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
	{
		size_t p = objFilePath.find_last_of("/\\");
		if (p == std::string::npos) {
			dir = ".";
			file = objFilePath;
		} else {
			dir = objFilePath.substr(0, p);
			file = objFilePath.substr(p + 1);
		}
	}

	// LoadModelFile (glTF対応)
	Engine::ModelData md = Engine::Model::LoadModelFile(dir, file);
	if (md.vertices.empty())
		return 0;

	struct V3D {
		float px, py, pz;
		float nx, ny, nz;
		float u, v;
	};

	std::vector<V3D> verts;
	verts.reserve(md.vertices.size());
	for (const auto& v : md.vertices) {
		V3D o{};
		o.px = v.position.x;
		o.py = v.position.y;
		o.pz = v.position.z;
		o.nx = v.normal.x;
		o.ny = v.normal.y;
		o.nz = v.normal.z;
		o.u = v.texcoord.x;
		o.v = v.texcoord.y;
		verts.push_back(o);
	}

	std::vector<uint32_t> indices(verts.size());
	std::iota(indices.begin(), indices.end(), 0);

	Mesh mesh{};

	// RootNodeのLocalMatrixをメッシュの初期変形として保存
	mesh.defaultTransform = md.rootNode.localMatrix;

	{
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

		if (FAILED(dev_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&mesh.vb))))
			return 0;

		void* map = nullptr;
		mesh.vb->Map(0, nullptr, &map);
		std::memcpy(map, verts.data(), vbBytes);
		mesh.vb->Unmap(0, nullptr);

		mesh.vbView.BufferLocation = mesh.vb->GetGPUVirtualAddress();
		mesh.vbView.SizeInBytes = vbBytes;
		mesh.vbView.StrideInBytes = sizeof(V3D);
	}

	{
		const UINT ibBytes = (UINT)(sizeof(uint32_t) * indices.size());

		D3D12_HEAP_PROPERTIES heap{};
		heap.Type = D3D12_HEAP_TYPE_UPLOAD;

		D3D12_RESOURCE_DESC desc{};
		desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
		desc.Width = ibBytes;
		desc.Height = 1;
		desc.DepthOrArraySize = 1;
		desc.MipLevels = 1;
		desc.SampleDesc.Count = 1;
		desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

		if (FAILED(dev_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&mesh.ib))))
			return 0;

		void* map = nullptr;
		mesh.ib->Map(0, nullptr, &map);
		std::memcpy(map, indices.data(), ibBytes);
		mesh.ib->Unmap(0, nullptr);

		mesh.ibView.BufferLocation = mesh.ib->GetGPUVirtualAddress();
		mesh.ibView.SizeInBytes = ibBytes;
		mesh.ibView.Format = DXGI_FORMAT_R32_UINT;
	}

	mesh.indexCount = (uint32_t)indices.size();

	const MeshHandle handle = (MeshHandle)meshes_.size();
	meshes_.push_back(mesh);
	meshCache_[objFilePath] = handle;
	return handle;
}

void Renderer::DrawMesh(MeshHandle meshH, TextureHandle texH, const Transform& tr, const Vector4& mulColor) {
	if (meshH == 0 || texH == 0)
		return;
	if (meshH >= meshes_.size() || texH >= textures_.size())
		return;

	auto& mesh = meshes_[meshH];
	auto& tex = textures_[texH];

	const uint32_t fi = window_->FrameIndex();

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324)
#endif
	struct alignas(256) CBObj {
		Matrix4x4 world;
		Matrix4x4 worldInvT; // 法線用
		float color[4];
	};
#ifdef _MSC_VER
#pragma warning(pop)
#endif

	CBObj cb{};
	// ワールド行列の計算
	Matrix4x4 worldMat = Matrix4x4::Multiply(mesh.defaultTransform, tr.ToMatrix());
	cb.world = worldMat;

	// 非均一スケール対応のための法線用行列(逆転置)の計算
	XMMATRIX xmWorld = M4ToXM(worldMat);
	XMVECTOR det;
	XMMATRIX xmInv = XMMatrixInverse(&det, xmWorld);
	XMMATRIX xmInvT = XMMatrixTranspose(xmInv);
	cb.worldInvT = XMToM4(xmInvT);

	cb.color[0] = mulColor.x;
	cb.color[1] = mulColor.y;
	cb.color[2] = mulColor.z;
	cb.color[3] = mulColor.w;

	const uint32_t cbOff = upload_[fi].Allocate(sizeof(CBObj), 256);
	if (cbOff == UINT32_MAX)
		return;

	std::memcpy(upload_[fi].mapped + cbOff, &cb, sizeof(CBObj));
	const D3D12_GPU_VIRTUAL_ADDRESS cbObjAddr = upload_[fi].buffer->GetGPUVirtualAddress() + cbOff;

	ID3D12DescriptorHeap* heaps[] = {srvHeap_};
	list_->SetDescriptorHeaps(1, heaps);

	list_->SetPipelineState(pso3D_.Get());
	list_->SetGraphicsRootSignature(rootSig3D_.Get());

	list_->RSSetViewports(1, &viewport_);
	list_->RSSetScissorRects(1, &scissor_);

	list_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	list_->IASetVertexBuffers(0, 1, &mesh.vbView);
	list_->IASetIndexBuffer(&mesh.ibView);

	list_->SetGraphicsRootConstantBufferView(0, cbFrameAddr_); // b0
	list_->SetGraphicsRootConstantBufferView(1, cbObjAddr);    // b1
	list_->SetGraphicsRootConstantBufferView(2, cbLightAddr_); // b2
	list_->SetGraphicsRootDescriptorTable(3, tex.srvGpu);      // t0

	list_->DrawIndexedInstanced(mesh.indexCount, 1, 0, 0, 0);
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

bool Renderer::InitPostProcess_() {
	// 1) Offscreen render target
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
		HRESULT hr = dev_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, &cv, IID_PPV_ARGS(&ppSceneColor_));
		if (FAILED(hr))
			return false;

		ppSceneState_ = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

		// RTV heap (1個)
		D3D12_DESCRIPTOR_HEAP_DESC hd{};
		hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
		hd.NumDescriptors = 1;
		if (FAILED(dev_->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&ppRtvHeap_))))
			return false;

		ppRtv_ = ppRtvHeap_->GetCPUDescriptorHandleForHeapStart();
		dev_->CreateRenderTargetView(ppSceneColor_.Get(), nullptr, ppRtv_);

		// SRV (WindowDX の SRV heap に確保)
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

	// 2) PostProcess pipeline (fullscreen triangle)
	{
		static const char* kVSPP = R"(
struct VSOut {
    float4 svpos : SV_POSITION;
    float2 uv    : TEXCOORD0;
};
VSOut main(uint vid : SV_VertexID)
{
    // Fullscreen triangle
    float2 p;
    if (vid == 0) p = float2(-1, -1);
    else if (vid == 1) p = float2(-1,  3);
    else p = float2( 3, -1);

    VSOut o;
    o.svpos = float4(p, 0, 1);
    // NDC -> UV（大三角形用）
    o.uv = float2((p.x + 1) * 0.5, 1.0 - (p.y + 1) * 0.5);
    return o;
}
)";

		static const char* kPSPP = R"(
Texture2D gScene : register(t0);
SamplerState gSmp : register(s0);

cbuffer CBPost : register(b0)
{
    float gTime;
    float gNoiseStrength;
    float gDistortion;
    float gChromaShift;
    float gVignette;
    float gScanline;
    float2 pad;
};

float hash(float2 p) {
    return frac(sin(dot(p, float2(12.9898,78.233))) * 43758.5453);
}

float4 main(float4 svpos:SV_POSITION, float2 uv:TEXCOORD0) : SV_TARGET
{
    // wave distortion
    float wave = sin(uv.y * 900.0 + gTime * 12.0) * gDistortion;
    float2 uvd = uv + float2(wave, 0);

    // chroma shift
    float2 o = float2(gChromaShift, 0);
    float r = gScene.Sample(gSmp, uvd + o).r;
    float g = gScene.Sample(gSmp, uvd).g;
    float b = gScene.Sample(gSmp, uvd - o).b;
    float3 col = float3(r,g,b);

    // scanline
    float s = sin(uv.y * 900.0) * gScanline;
    col -= s.xxx;

    // noise
    float n = (hash(uv * 1000.0 + gTime) - 0.5) * gNoiseStrength;
    col += n.xxx;

    // vignette
    float2 d = uv - 0.5;
    float v = 1.0 - dot(d,d) * (1.5 / max(gVignette, 0.001));
    col *= saturate(v);

    return float4(col, 1);
}
)";

		auto vs = CompileShader(kVSPP, "main", "vs_5_0");
		// シェーダーファイルが見つからない場合のフォールバックとして埋め込みシェーダーを使うならここを修正
		// 現在はファイルを指定しているのでそのままにします
		auto ps = CompileShaderFromFile(L"Resources/shaders/CRTPost.hlsl", "main", "ps_5_0");

		// もしファイルがないなら埋め込みを使うロジック
		if (!ps) {
			ps = CompileShader(kPSPP, "main", "ps_5_0");
		}

		if (!vs || !ps)
			return false;

		CD3DX12_DESCRIPTOR_RANGE rangeSRV;
		rangeSRV.Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0);

		CD3DX12_ROOT_PARAMETER params[2]{};
		params[0].InitAsConstantBufferView(0);                                        // b0
		params[1].InitAsDescriptorTable(1, &rangeSRV, D3D12_SHADER_VISIBILITY_PIXEL); // t0

		CD3DX12_STATIC_SAMPLER_DESC samp(0, D3D12_FILTER_MIN_MAG_MIP_LINEAR);

		CD3DX12_ROOT_SIGNATURE_DESC rs{};
		rs.Init(_countof(params), params, 1, &samp, D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT);

		ComPtr<ID3DBlob> sig, err;
		if (FAILED(D3D12SerializeRootSignature(&rs, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err))) {
			if (err)
				::MessageBoxA(nullptr, (const char*)err->GetBufferPointer(), "RootSigPP Error", MB_OK);
			return false;
		}

		if (FAILED(dev_->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&rootSigPP_))))
			return false;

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
		pso.BlendState = CD3DX12_BLEND_DESC(D3D12_DEFAULT);

		pso.DepthStencilState = CD3DX12_DEPTH_STENCIL_DESC(D3D12_DEFAULT);
		pso.DepthStencilState.DepthEnable = FALSE;
		pso.DSVFormat = DXGI_FORMAT_UNKNOWN;

		if (FAILED(dev_->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&psoPP_))))
			return false;
	}

	return true;
}

} // namespace Engine