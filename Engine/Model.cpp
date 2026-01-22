#include "Model.h"

#include <cassert>
#include <cstdint>
#include <cstring>
#include <vector>

#include "d3dx12.h" // 例: externals/DirectXTex/d3dx12.h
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

// フルパスを dir / file に分割（filesystem 不使用）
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
	[[maybe_unused]] HRESULT hr = device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&res));
	assert(SUCCEEDED(hr));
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
	[[maybe_unused]] HRESULT hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&tex));
	assert(SUCCEEDED(hr));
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
ModelData Model::LoadObj(const std::string& dir, const std::string& objFile) {
	ModelData modelData{};

	// 1. Assimpでファイルを読み込む
	Assimp::Importer importer;
	std::string filePath = dir + "/" + objFile;

	// スライド10, 12: フラグ設定
	// aiProcess_FlipWindingOrder: 三角形の並び順を逆にする
	// aiProcess_FlipUVs: UVを上下反転する
	// aiProcess_Triangulate: 四角形ポリゴンなどを三角形に分割する
	const aiScene* scene = importer.ReadFile(filePath.c_str(), aiProcess_FlipWindingOrder | aiProcess_FlipUVs | aiProcess_Triangulate);

	// 読み込み失敗チェック
	if (!scene || scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE || !scene->mRootNode) {
		// 失敗時（ログ出すなど）
		assert(false && "Assimp ReadFile failed");
		return modelData;
	}

	// 2. Meshを解析する（スライド11）
	// 単一モデル前提で、全てのメッシュを結合して処理する
	for (unsigned int i = 0; i < scene->mNumMeshes; ++i) {
		aiMesh* mesh = scene->mMeshes[i];

		// 法線がない、UVがないなどのチェックは必要に応じて
		// assert(mesh->HasNormals());
		// assert(mesh->HasTextureCoords(0));

		// 3. Faceを解析する（スライド12）
		for (unsigned int faceIndex = 0; faceIndex < mesh->mNumFaces; ++faceIndex) {
			aiFace& face = mesh->mFaces[faceIndex];
			// 三角形のみサポート（Triangulateしてるので基本3になるはず）
			assert(face.mNumIndices == 3);

			// 4. Vertexを解析する（スライド13）
			for (unsigned int element = 0; element < face.mNumIndices; ++element) {
				uint32_t vertexIndex = face.mIndices[element];

				// Assimpのデータ取得
				aiVector3D& position = mesh->mVertices[vertexIndex];
				aiVector3D& normal = mesh->mNormals[vertexIndex];
				// UVがない場合は0埋め
				aiVector3D texcoord = {0, 0, 0};
				if (mesh->HasTextureCoords(0)) {
					texcoord = mesh->mTextureCoords[0][vertexIndex];
				}

				VertexData vertex{};
				vertex.position = {position.x, position.y, position.z, 1.0f};
				vertex.normal = {normal.x, normal.y, normal.z};
				vertex.texcoord = {texcoord.x, texcoord.y};

				// 座標変換：右手系 -> 左手系
				// スライド13の手動対処: xを反転
				vertex.position.x *= -1.0f;
				vertex.normal.x *= -1.0f;

				modelData.vertices.push_back(vertex);
			}
		}
	}

	// 5. Materialを解析する（スライド14）
	// 簡易的に最初のDiffuseテクスチャを採用する
	if (scene->HasMaterials()) {
		for (unsigned int i = 0; i < scene->mNumMaterials; ++i) {
			aiMaterial* material = scene->mMaterials[i];
			if (material->GetTextureCount(aiTextureType_DIFFUSE) > 0) {
				aiString str;
				material->GetTexture(aiTextureType_DIFFUSE, 0, &str);
				// フルパスを作成
				modelData.material.textureFilePath = dir + "/" + str.C_Str();
				// 1つ見つけたら終了（マルチマテリアル非対応の簡易実装）
				break;
			}
		}
	}

	return modelData;
}

// --------------------- Model 本体 ---------------------
bool Model::Load(ID3D12Device* device, ID3D12GraphicsCommandList* cmd, const std::string& objPath) {
	std::string dir, file;
	SplitPath(objPath, dir, file);

	// Assimpを使った読み込み
	data_ = LoadObj(dir, file);

	// 頂点バッファ作成
	if (data_.vertices.empty())
		return false;

	vb_ = CreateBufferResource(device, sizeof(VertexData) * data_.vertices.size());
	vbv_.BufferLocation = vb_->GetGPUVirtualAddress();
	vbv_.SizeInBytes = UINT(sizeof(VertexData) * data_.vertices.size());
	vbv_.StrideInBytes = sizeof(VertexData);

	// 頂点データ転送
	{
		VertexData* map = nullptr;
		vb_->Map(0, nullptr, reinterpret_cast<void**>(&map));
		std::memcpy(map, data_.vertices.data(), sizeof(VertexData) * data_.vertices.size());
		vb_->Unmap(0, nullptr);
	}

	// テクスチャ読み込み
	hasTexture_ = false;
	if (!data_.material.textureFilePath.empty()) {
		DirectX::ScratchImage mip;
		auto w = ToWide(data_.material.textureFilePath);

		// ファイル拡張子によって読み込み関数を変える場合があるが、
		// Assimpから来るパスは大抵画像ファイルなので LoadFromWICFile で試行する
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