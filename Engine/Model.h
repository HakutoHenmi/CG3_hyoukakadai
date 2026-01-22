#pragma once
#include <DirectXMath.h>
#include <DirectXTex.h>
#include <d3d12.h>
#include <map> // ★追加
#include <string>
#include <vector>
#include <wrl.h>

#include "Matrix4x4.h"

namespace Engine {

// 頂点データ
struct VertexData {
	DirectX::XMFLOAT4 position;
	DirectX::XMFLOAT2 texcoord;
	DirectX::XMFLOAT3 normal;
	DirectX::XMFLOAT4 color;
};

struct MaterialData {
	std::string textureFilePath;
};

// メッシュデータ
struct MeshData {
	std::vector<VertexData> vertices;
	std::vector<uint32_t> indices;
	int materialIndex = 0;
};

// --- ★追加: アニメーション関連構造体 ---

// キーフレーム (時間と値のペア)
template<typename T> struct Keyframe {
	float time;
	T value;
};

// ノードアニメーション (1つのノードに対する動き)
struct NodeAnimation {
	std::vector<Keyframe<DirectX::XMFLOAT3>> translations; // 位置キー
	std::vector<Keyframe<DirectX::XMFLOAT4>> rotations;    // 回転キー (Quaternion)
	std::vector<Keyframe<DirectX::XMFLOAT3>> scales;       // スケールキー
};

// アニメーション全体
struct Animation {
	std::string name;
	float duration = 0.0f;
	float ticksPerSecond = 0.0f;
	// ノード名 -> アニメーションデータのマップ
	std::map<std::string, NodeAnimation> nodeAnimations;
};

// 階層構造ノード
struct Node {
	Matrix4x4 localMatrix;
	std::string name;
	std::vector<Node> children;
	std::vector<int> meshIndices; // このノードが持つメッシュのインデックスリスト
};

// モデル全体データ
struct ModelData {
	std::vector<MeshData> meshes;
	std::vector<MaterialData> materials;
	std::vector<Animation> animations; // ★追加: アニメーションリスト
	Node rootNode;
};

class Model {
public:
	// Assimpを使ってモデルファイル(obj, gltf, glb)を読み込む
	static ModelData LoadModelFile(const std::string& dir, const std::string& file);

	// ヘルパー関数
	static Microsoft::WRL::ComPtr<ID3D12Resource> CreateBufferResource(ID3D12Device* device, size_t sizeInBytes);
	static Microsoft::WRL::ComPtr<ID3D12Resource> CreateTextureResource(ID3D12Device* device, const DirectX::TexMetadata& meta);
	static Microsoft::WRL::ComPtr<ID3D12Resource> UploadTextureData(ID3D12Resource* texture, const DirectX::ScratchImage& mipImages, ID3D12Device* device, ID3D12GraphicsCommandList* cmd);
};

} // namespace Engine