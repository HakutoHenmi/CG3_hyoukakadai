// Engine/Renderer.h
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#include <d3d12.h>
#include <wrl/client.h>

#include "Camera.h"
#include "Matrix4x4.h"
#include "Transform.h"
#include "WindowDX.h"

// Model.h のアニメーション定義を利用するためインクルード
#include "Model.h"

namespace Engine {

class Renderer final {
public:
	using MeshHandle = uint32_t;
	using TextureHandle = uint32_t;

	struct SpriteDesc {
		float x = 0.0f;
		float y = 0.0f;
		float w = 64.0f;
		float h = 64.0f;
		float rotationRad = 0.0f;
		Vector4 color{1, 1, 1, 1};
	};

	// --- ライト構造体 ---
	struct DirectionalLight {
		Vector3 direction;
		float _pad0;
		Vector3 color;
		float _pad1;
		uint32_t enabled = 0;
		float _pad2[3];
	};

	struct PointLight {
		Vector3 position;
		float _pad0;
		Vector3 color;
		float range = 10.0f;
		Vector3 atten{1.0f, 0.1f, 0.01f};
		float _pad1;
		uint32_t enabled = 0;
		float _pad2[3];
	};

	struct SpotLight {
		Vector3 position;
		float _pad0;
		Vector3 direction;
		float range = 20.0f;
		Vector3 color;
		float innerCos = 0.98f;
		Vector3 atten{1.0f, 0.1f, 0.01f};
		float outerCos = 0.90f;
		uint32_t enabled = 0;
		float _pad[3];
	};

	struct AreaLight {
		Vector3 position;
		float _pad0;
		Vector3 color;
		float range = 10.0f;
		Vector3 right;
		float halfWidth = 1.0f;
		Vector3 up;
		float halfHeight = 1.0f;
		Vector3 direction;
		float _pad1;
		Vector3 atten{1.0f, 0.1f, 0.01f};
		float _pad2;
		uint32_t enabled = 0;
		float _pad3[3];
	};

	static constexpr int kMaxDirLights = 1;
	static constexpr int kMaxPointLights = 4;
	static constexpr int kMaxSpotLights = 4;
	static constexpr int kMaxAreaLights = 4;
	// 最大ボーン数
	static constexpr int kMaxBones = 256;

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324)
#endif
	struct alignas(256) LightCB {
		Vector3 ambientColor{0.1f, 0.1f, 0.1f};
		float _pad0 = 0.0f;

		DirectionalLight dirLights[kMaxDirLights];
		PointLight pointLights[kMaxPointLights];
		SpotLight spotLights[kMaxSpotLights];
		AreaLight areaLights[kMaxAreaLights];
	};

	// ボーン行列用定数バッファ
	struct alignas(256) BoneCB {
		Matrix4x4 bones[kMaxBones];
	};
#ifdef _MSC_VER
#pragma warning(pop)
#endif

	struct PostProcessParams {
		float time = 0.0f;
		float noiseStrength = 0.06f;
		float distortion = 0.0025f;
		float chromaShift = 0.0015f;
		float vignette = 0.75f;
		float scanline = 0.20f;
		float san = 0.0f;
	};

	// 階層構造・アニメーション用内部構造体
	struct SubMesh {
		Microsoft::WRL::ComPtr<ID3D12Resource> vb;
		Microsoft::WRL::ComPtr<ID3D12Resource> ib;
		D3D12_VERTEX_BUFFER_VIEW vbView{};
		D3D12_INDEX_BUFFER_VIEW ibView{};
		uint32_t indexCount = 0;
		int materialIndex = 0;
		// スキニングが必要かどうかのフラグ
		bool isSkinned = false;
		// テクスチャサンプラーモード (0:Wrap, 1:Clamp)
		int addressMode = 0;
		// ★追加: UVタイリングスケール (デフォルト 1.0)
		Vector2 uvScale = {1.0f, 1.0f};
	};

	struct Node {
		std::string name;
		Matrix4x4 localMatrix;   // 現在のローカル行列
		Matrix4x4 globalMatrix;  // 現在のグローバル行列（アニメーション計算用）
		Matrix4x4 defaultMatrix; // 初期ポーズ
		std::vector<int> subMeshIndices;
		std::vector<Node> children;
	};

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324)
#endif
	struct Mesh {
		std::vector<SubMesh> subMeshes;
		Node rootNode;
		std::vector<Engine::Animation> animations;
		// スキニング情報
		std::vector<Engine::BoneInfo> bones;
		std::map<std::string, int> boneMapping;
		BoneCB boneCBData; // 現在のフレームのボーン行列
	};
#ifdef _MSC_VER
#pragma warning(pop)
#endif

public:
	Renderer() = default;
	~Renderer();
	Renderer(const Renderer&) = delete;
	Renderer& operator=(const Renderer&) = delete;

	bool Initialize(WindowDX* window);
	void Shutdown();
	static Renderer* GetInstance() { return instance_; }

	void BeginFrame(const float clearColorRGBA[4]);
	void EndFrame();

	void SetPostProcessEnabled(bool on) { ppEnabled_ = on; }
	bool GetPostProcessEnabled() const { return ppEnabled_; }
	void SetPostProcessParams(const PostProcessParams& p) { ppParams_ = p; }
	const PostProcessParams& GetPostProcessParams() const { return ppParams_; }
	D3D12_GPU_DESCRIPTOR_HANDLE GetPostProcessSRV() const { return ppSrvGpu_; }

	void SetCamera(const Camera& camera);
	void SetLightCB(const LightCB& cb) { lightCB_ = cb; }
	LightCB GetLightCB() const { return lightCB_; }

	TextureHandle LoadTexture2D(const std::string& filePath, bool sRGB = true);
	MeshHandle LoadObjMesh(const std::string& objFilePath);

	// アニメーション更新関数
	void UpdateModelAnimation(MeshHandle meshHandle, float time, bool loop = true, int animIndex = 0);

	void DrawMesh(MeshHandle mesh, TextureHandle texture, const Transform& transform, const Vector4& mulColor);
	// デバッグ用スケルトン描画
	void DrawSkeleton(MeshHandle mesh, const Transform& transform);

	void DrawSprite(TextureHandle texture, const SpriteDesc& sprite);

	// エディターからの変更用アクセサ
	void SetMeshAddressMode(MeshHandle mesh, int mode);
	int GetMeshAddressMode(MeshHandle mesh);

	// ★追加: UVスケール変更用アクセサ
	void SetMeshUVScale(MeshHandle mesh, const Vector2& scale);
	Vector2 GetMeshUVScale(MeshHandle mesh);

private:
	struct Texture {
		Microsoft::WRL::ComPtr<ID3D12Resource> res;
		D3D12_CPU_DESCRIPTOR_HANDLE srvCpu{};
		D3D12_GPU_DESCRIPTOR_HANDLE srvGpu{};
	};

	struct UploadRing {
		Microsoft::WRL::ComPtr<ID3D12Resource> buffer;
		uint8_t* mapped = nullptr;
		uint32_t sizeBytes = 0;
		uint32_t offset = 0;
		void Reset() { offset = 0; }
		uint32_t Allocate(uint32_t bytes, uint32_t alignment);
	};

	uint32_t AllocateSrvIndex();
	Microsoft::WRL::ComPtr<ID3DBlob> CompileShader(const char* src, const char* entry, const char* target);
	Microsoft::WRL::ComPtr<ID3DBlob> CompileShaderFromFile(const wchar_t* filePath, const char* entry, const char* target);

	bool InitPipelines();
	bool InitPostProcess_();
	void WaitGPU();

	void DrawNodeRecursive(
	    const Node& node, const Matrix4x4& parentMat, const Mesh& mesh, TextureHandle texH, const Vector4& mulColor, D3D12_GPU_VIRTUAL_ADDRESS boneCBAddr, const Matrix4x4& objectWorldMat);

	void UpdateNodeRecursive(Node& node, const Matrix4x4& parentMat, const Engine::Animation& anim, float time);

	// ボーン行列計算用ヘルパー
	void ComputeBoneMatrices(Mesh& mesh, const Node& node);

private:
	static Renderer* instance_;
	WindowDX* window_ = nullptr;
	ID3D12Device* dev_ = nullptr;
	ID3D12GraphicsCommandList* list_ = nullptr;
	ID3D12CommandQueue* queue_ = nullptr;
	ID3D12DescriptorHeap* srvHeap_ = nullptr;
	uint32_t srvInc_ = 0;
	uint32_t srvCursor_ = 10;

	static constexpr uint32_t kFrameCount = 2;
	UploadRing upload_[kFrameCount]{};

	Microsoft::WRL::ComPtr<ID3D12RootSignature> rootSig3D_;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> pso3D_;
	Microsoft::WRL::ComPtr<ID3D12RootSignature> rootSig2D_;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> pso2D_;

	D3D12_VIEWPORT viewport_{};
	D3D12_RECT scissor_{};

	bool ppEnabled_ = true;
	PostProcessParams ppParams_{};

	Microsoft::WRL::ComPtr<ID3D12Resource> ppSceneColor_;
	Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> ppRtvHeap_;
	D3D12_CPU_DESCRIPTOR_HANDLE ppRtv_{};
	D3D12_GPU_DESCRIPTOR_HANDLE ppSrvGpu_{};
	D3D12_RESOURCE_STATES ppSceneState_ = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

	Microsoft::WRL::ComPtr<ID3D12RootSignature> rootSigPP_;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> psoPP_;

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324)
#endif
	struct alignas(256) CBFrame {
		Matrix4x4 view;
		Matrix4x4 proj;
		Matrix4x4 viewProj;
		Vector3 cameraPos;
		float _pad0 = 0.0f;
	} cbFrame_{};
#ifdef _MSC_VER
#pragma warning(pop)
#endif

	LightCB lightCB_{};
	D3D12_GPU_VIRTUAL_ADDRESS cbFrameAddr_ = 0;
	D3D12_GPU_VIRTUAL_ADDRESS cbLightAddr_ = 0;

	std::vector<Mesh> meshes_;
	std::vector<Texture> textures_;
	std::unordered_map<std::string, TextureHandle> textureCache_;
	std::unordered_map<std::string, MeshHandle> meshCache_;
};

} // namespace Engine