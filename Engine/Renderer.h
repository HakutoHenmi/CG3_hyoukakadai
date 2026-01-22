// Engine/Renderer.h
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include <d3d12.h>
#include <wrl/client.h>

#include "Camera.h"
#include "Matrix4x4.h"
#include "Transform.h"
#include "WindowDX.h"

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

	struct SpotLight {
		Vector3 position;
		float range = 20.0f;
		Vector3 direction;
		float innerCos = 0.98f;
		Vector3 color;
		float outerCos = 0.94f;
		Vector3 atten;
		uint32_t enabled = 0;
		float _pad[3] = {0, 0, 0};
	};

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324)
#endif
	struct alignas(256) LightCB {
		Vector3 ambientColor;
		float _pad0 = 0.0f;
		SpotLight spot;
		float _pad1[16] = {};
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

public:
	Renderer() = default;
	~Renderer();

	Renderer(const Renderer&) = delete;
	Renderer& operator=(const Renderer&) = delete;

public:
	bool Initialize(WindowDX* window);
	void Shutdown();

	// ★追加: シングルトンアクセス
	static Renderer* GetInstance() { return instance_; }

	void BeginFrame(const float clearColorRGBA[4]);
	void EndFrame();

	void SetPostProcessEnabled(bool on) { ppEnabled_ = on; }
	bool GetPostProcessEnabled() const { return ppEnabled_; }

	void SetPostProcessParams(const PostProcessParams& p) { ppParams_ = p; }
	const PostProcessParams& GetPostProcessParams() const { return ppParams_; }

	// ImGui表示用
	D3D12_GPU_DESCRIPTOR_HANDLE GetPostProcessSRV() const { return ppSrvGpu_; }

	void SetCamera(const Camera& camera);
	void SetLightCB(const LightCB& cb) { lightCB_ = cb; }
	LightCB GetLightCB() const { return lightCB_; }

	TextureHandle LoadTexture2D(const std::string& filePath, bool sRGB = true);
	MeshHandle LoadObjMesh(const std::string& objFilePath);

	void DrawMesh(MeshHandle mesh, TextureHandle texture, const Transform& transform, const Vector4& mulColor);
	void DrawSprite(TextureHandle texture, const SpriteDesc& sprite);

private:
	struct Mesh {
		Microsoft::WRL::ComPtr<ID3D12Resource> vb;
		Microsoft::WRL::ComPtr<ID3D12Resource> ib;
		D3D12_VERTEX_BUFFER_VIEW vbView{};
		D3D12_INDEX_BUFFER_VIEW ibView{};
		uint32_t indexCount = 0;
	};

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

private:
	uint32_t AllocateSrvIndex();
	Microsoft::WRL::ComPtr<ID3DBlob> CompileShader(const char* src, const char* entry, const char* target);
	Microsoft::WRL::ComPtr<ID3DBlob> CompileShaderFromFile(const wchar_t* filePath, const char* entry, const char* target);

	bool InitPipelines();
	bool InitPostProcess_();

	void WaitGPU();

private:
	// ★追加: 自身のインスタンス保持用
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