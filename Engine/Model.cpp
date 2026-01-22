#include "Model.h"
#include "d3dx12.h"
#include <DirectXTex.h>
#include <Windows.h> // OutputDebugString用
#include <cassert>
#include <filesystem>
#include <string>
#include <vector>

#include <assimp/Importer.hpp>
#include <assimp/postprocess.h>
#include <assimp/scene.h>

using Microsoft::WRL::ComPtr;

namespace Engine {

static std::wstring ToWide(const std::string& s) {
	if (s.empty())
		return {};
	int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
	std::wstring w(n - 1, 0);
	MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
	return w;
}

// --------------------- GPU ユーティリティ (変更なし) ---------------------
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
	for (size_t i = 0; i < mipImages.GetImageCount(); ++i) {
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

static Node ReadNode(aiNode* node) {
	Node result;
	aiMatrix4x4 m = node->mTransformation;
	m.Transpose();
	result.localMatrix.m[0][0] = m.a1;
	result.localMatrix.m[0][1] = m.a2;
	result.localMatrix.m[0][2] = m.a3;
	result.localMatrix.m[0][3] = m.a4;
	result.localMatrix.m[1][0] = m.b1;
	result.localMatrix.m[1][1] = m.b2;
	result.localMatrix.m[1][2] = m.b3;
	result.localMatrix.m[1][3] = m.b4;
	result.localMatrix.m[2][0] = m.c1;
	result.localMatrix.m[2][1] = m.c2;
	result.localMatrix.m[2][2] = m.c3;
	result.localMatrix.m[2][3] = m.c4;
	result.localMatrix.m[3][0] = m.d1;
	result.localMatrix.m[3][1] = m.d2;
	result.localMatrix.m[3][2] = m.d3;
	result.localMatrix.m[3][3] = m.d4;

	result.name = node->mName.C_Str();

	result.meshIndices.resize(node->mNumMeshes);
	for (unsigned int i = 0; i < node->mNumMeshes; ++i) {
		result.meshIndices[i] = node->mMeshes[i];
	}

	result.children.resize(node->mNumChildren);
	for (unsigned int i = 0; i < node->mNumChildren; ++i) {
		result.children[i] = ReadNode(node->mChildren[i]);
	}
	return result;
}

ModelData Model::LoadModelFile(const std::string& dir, const std::string& file) {
	ModelData modelData{};
	Assimp::Importer importer;
	std::string filePath = dir + "/" + file;

	// ファイル存在チェック
	if (!std::filesystem::exists(filePath)) {
		std::string msg = "Error: File not found: " + filePath + "\n";
		OutputDebugStringA(msg.c_str());
		assert(false && "File not found");
		return modelData;
	}

	// フラグ追加: 法線がない場合に自動生成する (aiProcess_GenNormals)
	const aiScene* scene = importer.ReadFile(
	    filePath.c_str(),
	    aiProcess_FlipWindingOrder | aiProcess_FlipUVs | aiProcess_Triangulate | aiProcess_GenNormals // ★追加: 法線がない場合に計算する
	);

	if (!scene || scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE || !scene->mRootNode) {
		// エラー内容を出力ウィンドウに表示
		std::string err = importer.GetErrorString();
		OutputDebugStringA("Assimp Error: ");
		OutputDebugStringA(err.c_str());
		OutputDebugStringA("\n");
		assert(false && "Assimp ReadFile failed");
		return modelData;
	}

	// 1. Mesh
	for (unsigned int i = 0; i < scene->mNumMeshes; ++i) {
		aiMesh* mesh = scene->mMeshes[i];
		MeshData meshData;
		meshData.materialIndex = mesh->mMaterialIndex;

		for (unsigned int v = 0; v < mesh->mNumVertices; ++v) {
			aiVector3D& pos = mesh->mVertices[v];

			// ★修正: 安全な法線取得（GenNormalsでも生成できなかった場合の保険）
			aiVector3D nrm = {0, 1, 0};
			if (mesh->HasNormals()) {
				nrm = mesh->mNormals[v];
			}

			// ★修正: 安全なUV取得
			aiVector3D uv = {0, 0, 0};
			if (mesh->HasTextureCoords(0)) {
				uv = mesh->mTextureCoords[0][v];
			}

			VertexData vertex{};
			vertex.position = {pos.x, pos.y, pos.z, 1.0f};
			vertex.normal = {nrm.x, nrm.y, nrm.z};
			vertex.texcoord = {uv.x, uv.y};

			// ★修正: 安全な頂点カラー取得
			if (mesh->HasVertexColors(0)) {
				vertex.color = {mesh->mColors[0][v].r, mesh->mColors[0][v].g, mesh->mColors[0][v].b, mesh->mColors[0][v].a};
			} else {
				vertex.color = {1.0f, 1.0f, 1.0f, 1.0f};
			}

			// 座標系の補正 (右手->左手)
			vertex.position.x *= -1.0f;
			vertex.normal.x *= -1.0f;

			meshData.vertices.push_back(vertex);
		}

		for (unsigned int f = 0; f < mesh->mNumFaces; ++f) {
			aiFace& face = mesh->mFaces[f];
			for (unsigned int j = 0; j < face.mNumIndices; ++j) {
				meshData.indices.push_back(face.mIndices[j]);
			}
		}
		modelData.meshes.push_back(meshData);
	}

	// 2. Material
	if (scene->HasMaterials()) {
		for (unsigned int i = 0; i < scene->mNumMaterials; ++i) {
			aiMaterial* mat = scene->mMaterials[i];
			MaterialData mData;
			if (mat->GetTextureCount(aiTextureType_DIFFUSE) > 0) {
				aiString str;
				mat->GetTexture(aiTextureType_DIFFUSE, 0, &str);
				mData.textureFilePath = dir + "/" + str.C_Str();
			}
			modelData.materials.push_back(mData);
		}
	}

	// 3. Animation
	if (scene->HasAnimations()) {
		for (unsigned int i = 0; i < scene->mNumAnimations; ++i) {
			aiAnimation* aiAnim = scene->mAnimations[i];
			Animation anim;
			anim.name = aiAnim->mName.C_Str();
			anim.duration = (float)aiAnim->mDuration;
			anim.ticksPerSecond = (float)aiAnim->mTicksPerSecond;
			if (anim.ticksPerSecond == 0.0f)
				anim.ticksPerSecond = 25.0f;

			for (unsigned int c = 0; c < aiAnim->mNumChannels; ++c) {
				aiNodeAnim* ch = aiAnim->mChannels[c];
				std::string nodeName = ch->mNodeName.C_Str();
				NodeAnimation na;

				for (unsigned int k = 0; k < ch->mNumPositionKeys; ++k) {
					aiVectorKey& key = ch->mPositionKeys[k];
					// 位置も座標系補正が必要(x反転)
					na.translations.push_back({
					    (float)key.mTime, {(float)key.mValue.x * -1.0f, (float)key.mValue.y, (float)key.mValue.z}
                    });
				}
				for (unsigned int k = 0; k < ch->mNumRotationKeys; ++k) {
					aiQuatKey& key = ch->mRotationKeys[k];
					// クォータニオン補正: 簡易的に X, Y要素を反転
					na.rotations.push_back({
					    (float)key.mTime, {(float)key.mValue.x, (float)-key.mValue.y, (float)-key.mValue.z, (float)key.mValue.w}
                    });
				}
				for (unsigned int k = 0; k < ch->mNumScalingKeys; ++k) {
					aiVectorKey& key = ch->mScalingKeys[k];
					na.scales.push_back({
					    (float)key.mTime, {(float)key.mValue.x, (float)key.mValue.y, (float)key.mValue.z}
                    });
				}
				anim.nodeAnimations[nodeName] = na;
			}
			modelData.animations.push_back(anim);
		}
	}

	modelData.rootNode = ReadNode(scene->mRootNode);
	return modelData;
}

} // namespace Engine