#pragma once
#include <DirectXMath.h>
#include <DirectXTex.h>
#include <d3d12.h>
#include <map>
#include <string>
#include <vector>
#include <wrl.h>

#include "Matrix4x4.h"

namespace Engine {

// 定数: 1頂点あたりの最大ボーン影響数
static const int kMaxBoneInfluence = 4;

// 頂点データ (Skinning対応)
struct VertexData {
	DirectX::XMFLOAT4 position;
	DirectX::XMFLOAT2 texcoord;
	DirectX::XMFLOAT3 normal;
	DirectX::XMFLOAT4 color;
	// ★追加: スキニング用データ
	float weights[kMaxBoneInfluence];
	int32_t boneIndices[kMaxBoneInfluence];
};

struct MaterialData {
	std::string textureFilePath;
	// ★追加: テクスチャサンプラー設定 (0 = Wrap/繰り返し, 1 = Clamp/端引き伸ばし)
	int addressMode = 0;
};

struct MeshData {
	std::vector<VertexData> vertices;
	std::vector<uint32_t> indices;
	int materialIndex = 0;
};

// --- アニメーション関連 ---

template<typename T> struct Keyframe {
	float time;
	T value;
};

struct NodeAnimation {
	std::vector<Keyframe<DirectX::XMFLOAT3>> translations;
	std::vector<Keyframe<DirectX::XMFLOAT4>> rotations;
	std::vector<Keyframe<DirectX::XMFLOAT3>> scales;
};

struct Animation {
	std::string name;
	float duration = 0.0f;
	float ticksPerSecond = 0.0f;
	std::map<std::string, NodeAnimation> nodeAnimations;
};

struct Node {
	Matrix4x4 localMatrix;
	std::string name;
	std::vector<Node> children;
	std::vector<int> meshIndices;
};

// ★追加: ボーン情報
struct BoneInfo {
	std::string name;
	Matrix4x4 offsetMatrix; // Inverse Bind Matrix
};

struct ModelData {
	std::vector<MeshData> meshes;
	std::vector<MaterialData> materials;
	std::vector<Animation> animations;
	Node rootNode;
	// ★追加: モデル全体のボーンリスト
	std::vector<BoneInfo> bones;
	std::map<std::string, int> boneMapping; // ボーン名 -> Index
};

class Model {
public:
	static ModelData LoadModelFile(const std::string& dir, const std::string& file);

	static Microsoft::WRL::ComPtr<ID3D12Resource> CreateBufferResource(ID3D12Device* device, size_t sizeInBytes);
	static Microsoft::WRL::ComPtr<ID3D12Resource> CreateTextureResource(ID3D12Device* device, const DirectX::TexMetadata& meta);
	static Microsoft::WRL::ComPtr<ID3D12Resource> UploadTextureData(ID3D12Resource* texture, const DirectX::ScratchImage& mipImages, ID3D12Device* device, ID3D12GraphicsCommandList* cmd);
};

} // namespace Engine