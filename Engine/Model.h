// Model.h
#pragma once
#include "Matrix4x4.h" // Matrix4x4を使うため必須
#include <DirectXMath.h>
#include <DirectXTex.h>
#include <d3d12.h>
#include <string>
#include <vector>
#include <wrl.h>

namespace Engine {

struct VertexData {
	DirectX::XMFLOAT4 position;
	DirectX::XMFLOAT2 texcoord;
	DirectX::XMFLOAT3 normal;
};

struct MaterialData {
	std::string textureFilePath;
};

// ★追加: 階層構造を表すNode
struct Node {
	Matrix4x4 localMatrix;
	std::string name;
	std::vector<Node> children;
};

struct ModelData {
	std::vector<VertexData> vertices;
	MaterialData material;
	// ★追加: ルートノード
	Node rootNode;
};

class Model {
public:
	// objPath: 例 "resources/cube.obj" または "resources/plane.gltf"
	bool Load(ID3D12Device* device, ID3D12GraphicsCommandList* cmd, const std::string& objPath);

	void CreateSrv(ID3D12Device* device, ID3D12DescriptorHeap* srvHeap, UINT descriptorSize, UINT heapIndex);

	void Draw(ID3D12GraphicsCommandList* cmd, UINT rootSrvParamIndex = 1);

	UINT GetVertexCount() const { return static_cast<UINT>(data_.vertices.size()); }

	const D3D12_VERTEX_BUFFER_VIEW& GetVBV() const { return vbv_; }
	D3D12_GPU_DESCRIPTOR_HANDLE GetSrvGpu() const { return srvGpu_; }

	// ------------ 低レベルユーティリティ ------------
	static Microsoft::WRL::ComPtr<ID3D12Resource> CreateBufferResource(ID3D12Device* device, size_t sizeInBytes);

	static Microsoft::WRL::ComPtr<ID3D12Resource> CreateTextureResource(ID3D12Device* device, const DirectX::TexMetadata& meta);

	static Microsoft::WRL::ComPtr<ID3D12Resource> UploadTextureData(ID3D12Resource* texture, const DirectX::ScratchImage& mipImages, ID3D12Device* device, ID3D12GraphicsCommandList* cmd);

	// ------------ Assimp ローダ用 ------------
	// ★変更: LoadObj -> LoadModelFile
	static ModelData LoadModelFile(const std::string& dir, const std::string& file);

private:
	// ------------ メンバ ------------
	ModelData data_{};
	Microsoft::WRL::ComPtr<ID3D12Resource> vb_;
	D3D12_VERTEX_BUFFER_VIEW vbv_{};

	Microsoft::WRL::ComPtr<ID3D12Resource> tex_;
	Microsoft::WRL::ComPtr<ID3D12Resource> upload_;
	D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc_{};
	D3D12_GPU_DESCRIPTOR_HANDLE srvGpu_{};
	bool hasTexture_ = false;
};
} // namespace Engine