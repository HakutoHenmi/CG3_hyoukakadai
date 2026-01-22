// Model.cpp
#include "Model.h"

#include <cassert>
#include <cstdint>
#include <cstring>
#include <vector>

#include "d3dx12.h"
#include <DirectXTex.h>

// Assimp Includes
#include <assimp/Importer.hpp>
#include <assimp/postprocess.h>
#include <assimp/scene.h>

using Microsoft::WRL::ComPtr;

namespace Engine {

// 文字列 -> wstring
static std::wstring ToWide(const std::string& s) {
	if (s.empty())
		return {};
	int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
	std::wstring w(n - 1, 0);
	MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
	return w;
}

static void SplitPath(const std::string& full, std::string& dir, std::string& file) {
	size_t p = full.find_last_of("/\\");
	if (p == std::string::npos) {
		dir = ".";
		file = full;
	} else {
		dir = full.substr(0, p);
		file = full.substr(p + 1);
	}
}

// --------------------- GPU ユーティリティ ---------------------
// (省略: CreateBufferResource, CreateTextureResource, UploadTextureData は変更なしのためそのまま)
ComPtr<ID3D12Resource> Model::CreateBufferResource(ID3D12Device* device, size_t sizeInBytes) {
	D3D12_HEAP_PROPERTIES heap{};
	heap.Type = D3D12_HEAP_TYPE_UPLOAD;
	D3D12_RESOURCE_DESC desc{};
	desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
	desc.Width = sizeInBytes;
	desc.Height = 1;
	desc.DepthOrArraySize = 1;
	desc.MipLevels = 1;
	desc.SampleDesc.Count = 1;
	desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
	ComPtr<ID3D12Resource> res;
	device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&res));
	return res;
}

ComPtr<ID3D12Resource> Model::CreateTextureResource(ID3D12Device* device, const DirectX::TexMetadata& meta) {
	D3D12_RESOURCE_DESC rd{};
	rd.Width = UINT(meta.width);
	rd.Height = UINT(meta.height);
	rd.MipLevels = UINT16(meta.mipLevels);
	rd.DepthOrArraySize = UINT16(meta.arraySize);
	rd.Format = meta.format;
	rd.SampleDesc.Count = 1;
	rd.Dimension = D3D12_RESOURCE_DIMENSION(UINT(meta.dimension));
	rd.Flags = D3D12_RESOURCE_FLAG_NONE;
	D3D12_HEAP_PROPERTIES hp{};
	hp.Type = D3D12_HEAP_TYPE_DEFAULT;
	ComPtr<ID3D12Resource> tex;
	device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&tex));
	return tex;
}

ComPtr<ID3D12Resource> Model::UploadTextureData(ID3D12Resource* texture, const DirectX::ScratchImage& mipImages, ID3D12Device* device, ID3D12GraphicsCommandList* cmd) {
	std::vector<D3D12_SUBRESOURCE_DATA> subs;
	subs.reserve(mipImages.GetImageCount());
	const DirectX::Image* images = mipImages.GetImages();
	size_t imageCount = mipImages.GetImageCount();
	for (size_t i = 0; i < imageCount; ++i) {
		const DirectX::Image& img = images[i];
		D3D12_SUBRESOURCE_DATA sub{};
		sub.pData = img.pixels;
		sub.RowPitch = img.rowPitch;
		sub.SlicePitch = img.slicePitch;
		subs.push_back(sub);
	}
	uint64_t interSize = GetRequiredIntermediateSize(texture, 0, static_cast<UINT>(subs.size()));
	ComPtr<ID3D12Resource> inter = CreateBufferResource(device, interSize);
	UpdateSubresources(cmd, texture, inter.Get(), 0, 0, static_cast<UINT>(subs.size()), subs.data());
	D3D12_RESOURCE_BARRIER br{};
	br.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
	br.Transition.pResource = texture;
	br.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
	br.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
	br.Transition.StateAfter = D3D12_RESOURCE_STATE_GENERIC_READ;
	cmd->ResourceBarrier(1, &br);
	return inter;
}

// --------------------- Assimp ローダ ---------------------

// ★追加: Nodeを再帰的に読む関数 (スライド9参照)
Node ReadNode(aiNode* node) {
	Node result;

	// 1. 行列の取得と変換
	aiMatrix4x4 aiLocalMatrix = node->mTransformation;
	// Assimpの行列は行優先/列優先の解釈違いがあるため転置が必要
	aiLocalMatrix.Transpose();

	// float配列へのコピー
	result.localMatrix.m[0][0] = aiLocalMatrix.a1;
	result.localMatrix.m[0][1] = aiLocalMatrix.a2;
	result.localMatrix.m[0][2] = aiLocalMatrix.a3;
	result.localMatrix.m[0][3] = aiLocalMatrix.a4;
	result.localMatrix.m[1][0] = aiLocalMatrix.b1;
	result.localMatrix.m[1][1] = aiLocalMatrix.b2;
	result.localMatrix.m[1][2] = aiLocalMatrix.b3;
	result.localMatrix.m[1][3] = aiLocalMatrix.b4;
	result.localMatrix.m[2][0] = aiLocalMatrix.c1;
	result.localMatrix.m[2][1] = aiLocalMatrix.c2;
	result.localMatrix.m[2][2] = aiLocalMatrix.c3;
	result.localMatrix.m[2][3] = aiLocalMatrix.c4;
	result.localMatrix.m[3][0] = aiLocalMatrix.d1;
	result.localMatrix.m[3][1] = aiLocalMatrix.d2;
	result.localMatrix.m[3][2] = aiLocalMatrix.d3;
	result.localMatrix.m[3][3] = aiLocalMatrix.d4;

	// 2. 名前の取得
	result.name = node->mName.C_Str();

	// 3. 子ノードの取得（再帰）
	result.children.resize(node->mNumChildren);
	for (unsigned int i = 0; i < node->mNumChildren; ++i) {
		result.children[i] = ReadNode(node->mChildren[i]);
	}

	return result;
}

// ★変更: LoadObj -> LoadModelFile
ModelData Model::LoadModelFile(const std::string& dir, const std::string& file) {
	ModelData modelData{};

	Assimp::Importer importer;
	std::string filePath = dir + "/" + file;

	// glTFもOBJも読み込める
	const aiScene* scene = importer.ReadFile(filePath.c_str(), aiProcess_FlipWindingOrder | aiProcess_FlipUVs | aiProcess_Triangulate);

	if (!scene || scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE || !scene->mRootNode) {
		assert(false && "Assimp ReadFile failed");
		return modelData;
	}

	// -------------------------------------------------
	// メッシュの解析 (既存ロジック: 全メッシュを1つにまとめる)
	// -------------------------------------------------
	for (unsigned int i = 0; i < scene->mNumMeshes; ++i) {
		aiMesh* mesh = scene->mMeshes[i];
		for (unsigned int faceIndex = 0; faceIndex < mesh->mNumFaces; ++faceIndex) {
			aiFace& face = mesh->mFaces[faceIndex];
			assert(face.mNumIndices == 3);

			for (unsigned int element = 0; element < face.mNumIndices; ++element) {
				uint32_t vertexIndex = face.mIndices[element];

				aiVector3D& position = mesh->mVertices[vertexIndex];
				aiVector3D& normal = mesh->mNormals[vertexIndex];
				aiVector3D texcoord = {0, 0, 0};
				if (mesh->HasTextureCoords(0)) {
					texcoord = mesh->mTextureCoords[0][vertexIndex];
				}

				VertexData vertex{};
				vertex.position = {position.x, position.y, position.z, 1.0f};
				vertex.normal = {normal.x, normal.y, normal.z};
				vertex.texcoord = {texcoord.x, texcoord.y};

				// 左手系への変換 (OBJ/glTF共通の簡易対応)
				vertex.position.x *= -1.0f;
				vertex.normal.x *= -1.0f;

				modelData.vertices.push_back(vertex);
			}
		}
	}

	// マテリアル解析 (既存ロジック)
	if (scene->HasMaterials()) {
		for (unsigned int i = 0; i < scene->mNumMaterials; ++i) {
			aiMaterial* material = scene->mMaterials[i];
			if (material->GetTextureCount(aiTextureType_DIFFUSE) > 0) {
				aiString str;
				material->GetTexture(aiTextureType_DIFFUSE, 0, &str);
				modelData.material.textureFilePath = dir + "/" + str.C_Str();
				break;
			}
		}
	}

	// ★追加: RootNodeの解析 (スライド9)
	modelData.rootNode = ReadNode(scene->mRootNode);

	return modelData;
}

// --------------------- Model 本体 ---------------------
bool Model::Load(ID3D12Device* device, ID3D12GraphicsCommandList* cmd, const std::string& objPath) {
	std::string dir, file;
	SplitPath(objPath, dir, file);

	// ★変更: LoadModelFile呼び出し
	data_ = LoadModelFile(dir, file);

	if (data_.vertices.empty())
		return false;

	vb_ = CreateBufferResource(device, sizeof(VertexData) * data_.vertices.size());
	vbv_.BufferLocation = vb_->GetGPUVirtualAddress();
	vbv_.SizeInBytes = UINT(sizeof(VertexData) * data_.vertices.size());
	vbv_.StrideInBytes = sizeof(VertexData);

	{
		VertexData* map = nullptr;
		vb_->Map(0, nullptr, reinterpret_cast<void**>(&map));
		std::memcpy(map, data_.vertices.data(), sizeof(VertexData) * data_.vertices.size());
		vb_->Unmap(0, nullptr);
	}

	hasTexture_ = false;
	if (!data_.material.textureFilePath.empty()) {
		DirectX::ScratchImage mip;
		auto w = ToWide(data_.material.textureFilePath);
		HRESULT hr = DirectX::LoadFromWICFile(w.c_str(), DirectX::WIC_FLAGS_FORCE_SRGB, nullptr, mip);
		if (SUCCEEDED(hr)) {
			tex_ = CreateTextureResource(device, mip.GetMetadata());
			upload_ = UploadTextureData(tex_.Get(), mip, device, cmd);
			srvDesc_.Format = mip.GetMetadata().format;
			srvDesc_.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
			srvDesc_.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
			srvDesc_.Texture2D.MipLevels = UINT(mip.GetMetadata().mipLevels);
			hasTexture_ = true;
		}
	}
	return true;
}

void Model::CreateSrv(ID3D12Device* device, ID3D12DescriptorHeap* srvHeap, UINT descriptorSize, UINT heapIndex) {
	if (!hasTexture_)
		return;
	D3D12_CPU_DESCRIPTOR_HANDLE cpu = srvHeap->GetCPUDescriptorHandleForHeapStart();
	cpu.ptr += SIZE_T(descriptorSize) * heapIndex;
	srvGpu_ = srvHeap->GetGPUDescriptorHandleForHeapStart();
	srvGpu_.ptr += UINT64(descriptorSize) * heapIndex;
	device->CreateShaderResourceView(tex_.Get(), &srvDesc_, cpu);
}

void Model::Draw(ID3D12GraphicsCommandList* cmd, UINT rootSrvParamIndex) {
	cmd->IASetVertexBuffers(0, 1, &vbv_);
	cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	if (hasTexture_) {
		cmd->SetGraphicsRootDescriptorTable(rootSrvParamIndex, srvGpu_);
	}
	cmd->DrawInstanced((UINT)data_.vertices.size(), 1, 0, 0);
}

} // namespace Engine