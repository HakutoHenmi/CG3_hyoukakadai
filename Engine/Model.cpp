#include "Model.h"
#include "d3dx12.h"
#include <DirectXTex.h>
#include <Windows.h>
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

// Assimp行列 -> Engine::Matrix4x4 変換
static Matrix4x4 AiToMat(const aiMatrix4x4& m) {
	Matrix4x4 out;
	out.m[0][0] = m.a1;
	out.m[0][1] = m.a2;
	out.m[0][2] = m.a3;
	out.m[0][3] = m.a4;
	out.m[1][0] = m.b1;
	out.m[1][1] = m.b2;
	out.m[1][2] = m.b3;
	out.m[1][3] = m.b4;
	out.m[2][0] = m.c1;
	out.m[2][1] = m.c2;
	out.m[2][2] = m.c3;
	out.m[2][3] = m.c4;
	out.m[3][0] = m.d1;
	out.m[3][1] = m.d2;
	out.m[3][2] = m.d3;
	out.m[3][3] = m.d4;
	return Matrix4x4::Transpose(out);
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
	result.localMatrix = AiToMat(node->mTransformation);
	result.name = node->mName.C_Str();
	result.meshIndices.resize(node->mNumMeshes);
	for (unsigned int i = 0; i < node->mNumMeshes; ++i)
		result.meshIndices[i] = node->mMeshes[i];
	result.children.resize(node->mNumChildren);
	for (unsigned int i = 0; i < node->mNumChildren; ++i)
		result.children[i] = ReadNode(node->mChildren[i]);
	return result;
}

ModelData Model::LoadModelFile(const std::string& dir, const std::string& file) {
	ModelData modelData{};
	Assimp::Importer importer;
	std::string filePath = dir + "/" + file;

	if (!std::filesystem::exists(filePath)) {
		OutputDebugStringA(("Error: File not found: " + filePath + "\n").c_str());
		assert(false && "File not found");
		return modelData;
	}

	// 座標系変換フラグ(ConvertToLeftHanded)を使用
	const aiScene* scene =
	    importer.ReadFile(filePath.c_str(), aiProcess_FlipWindingOrder | aiProcess_FlipUVs | aiProcess_Triangulate | aiProcess_GenNormals | aiProcess_LimitBoneWeights | aiProcess_ConvertToLeftHanded);

	if (!scene || scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE || !scene->mRootNode) {
		OutputDebugStringA(("Assimp Error: " + std::string(importer.GetErrorString()) + "\n").c_str());
		assert(false && "Assimp ReadFile failed");
		return modelData;
	}

	// 1. Mesh Parsing
	for (unsigned int i = 0; i < scene->mNumMeshes; ++i) {
		aiMesh* mesh = scene->mMeshes[i];
		MeshData meshData;
		meshData.materialIndex = mesh->mMaterialIndex;

		meshData.vertices.resize(mesh->mNumVertices);
		for (unsigned int v = 0; v < mesh->mNumVertices; ++v) {
			VertexData& vertex = meshData.vertices[v];

			aiVector3D pos = mesh->mVertices[v];
			aiVector3D nrm = mesh->HasNormals() ? mesh->mNormals[v] : aiVector3D(0, 1, 0);
			aiVector3D uv = mesh->HasTextureCoords(0) ? mesh->mTextureCoords[0][v] : aiVector3D(0, 0, 0);

			vertex.position = {pos.x, pos.y, pos.z, 1.0f};
			vertex.normal = {nrm.x, nrm.y, nrm.z};
			vertex.texcoord = {uv.x, uv.y};

			if (mesh->HasVertexColors(0)) {
				vertex.color = {mesh->mColors[0][v].r, mesh->mColors[0][v].g, mesh->mColors[0][v].b, mesh->mColors[0][v].a};
			} else {
				vertex.color = {1.0f, 1.0f, 1.0f, 1.0f};
			}

			// ボーンウェイト初期化
			for (int b = 0; b < kMaxBoneInfluence; ++b) {
				vertex.boneIndices[b] = 0;
				vertex.weights[b] = 0.0f;
			}
		}

		// ボーン読み込み
		for (unsigned int b = 0; b < mesh->mNumBones; ++b) {
			aiBone* bone = mesh->mBones[b];
			std::string boneName = bone->mName.C_Str();
			int boneIndex = 0;

			if (modelData.boneMapping.find(boneName) == modelData.boneMapping.end()) {
				boneIndex = (int)modelData.bones.size();
				BoneInfo bi;
				bi.name = boneName;
				bi.offsetMatrix = AiToMat(bone->mOffsetMatrix);
				modelData.bones.push_back(bi);
				modelData.boneMapping[boneName] = boneIndex;
			} else {
				boneIndex = modelData.boneMapping[boneName];
			}

			for (unsigned int w = 0; w < bone->mNumWeights; ++w) {
				unsigned int vertexId = bone->mWeights[w].mVertexId;
				float weight = bone->mWeights[w].mWeight;
				for (int slot = 0; slot < kMaxBoneInfluence; ++slot) {
					if (meshData.vertices[vertexId].weights[slot] == 0.0f) {
						meshData.vertices[vertexId].boneIndices[slot] = boneIndex;
						meshData.vertices[vertexId].weights[slot] = weight;
						break;
					}
				}
			}
		}

		// Indices
		for (unsigned int f = 0; f < mesh->mNumFaces; ++f) {
			aiFace& face = mesh->mFaces[f];
			for (unsigned int j = 0; j < face.mNumIndices; ++j) {
				meshData.indices.push_back(face.mIndices[j]);
			}
		}
		modelData.meshes.push_back(meshData);
	}

	// 2. Material Parsing
	if (scene->HasMaterials()) {
		for (unsigned int i = 0; i < scene->mNumMaterials; ++i) {
			aiMaterial* mat = scene->mMaterials[i];
			MaterialData mData;
			if (mat->GetTextureCount(aiTextureType_DIFFUSE) > 0) {
				aiString str;
				mat->GetTexture(aiTextureType_DIFFUSE, 0, &str);
				mData.textureFilePath = dir + "/" + str.C_Str();

				// ★追加: サンプラー設定 (Wrap/Clamp) の読み取り
				aiTextureMapMode mapMode = aiTextureMapMode_Wrap;
				if (mat->Get(AI_MATKEY_MAPPINGMODE_U(aiTextureType_DIFFUSE, 0), mapMode) == AI_SUCCESS) {
					if (mapMode == aiTextureMapMode_Clamp) {
						mData.addressMode = 1; // Clamp
					} else {
						mData.addressMode = 0; // Wrap
					}
				}
			}
			modelData.materials.push_back(mData);
		}
	}

	// 3. Animation Parsing
	if (scene->HasAnimations()) {
		for (unsigned int i = 0; i < scene->mNumAnimations; ++i) {
			aiAnimation* aiAnim = scene->mAnimations[i];
			Animation anim;
			anim.name = aiAnim->mName.C_Str();
			anim.duration = (float)aiAnim->mDuration;
			anim.ticksPerSecond = (float)aiAnim->mTicksPerSecond != 0 ? (float)aiAnim->mTicksPerSecond : 1.0f;

			for (unsigned int c = 0; c < aiAnim->mNumChannels; ++c) {
				aiNodeAnim* ch = aiAnim->mChannels[c];
				std::string nodeName = ch->mNodeName.C_Str();
				NodeAnimation na;

				for (unsigned int k = 0; k < ch->mNumPositionKeys; ++k) {
					aiVectorKey& key = ch->mPositionKeys[k];
					na.translations.push_back({
					    (float)key.mTime, {(float)key.mValue.x, (float)key.mValue.y, (float)key.mValue.z}
                    });
				}
				for (unsigned int k = 0; k < ch->mNumRotationKeys; ++k) {
					aiQuatKey& key = ch->mRotationKeys[k];
					na.rotations.push_back({
					    (float)key.mTime, {(float)key.mValue.x, (float)key.mValue.y, (float)key.mValue.z, (float)key.mValue.w}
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