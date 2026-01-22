#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <Windows.h>
#include <cstdint>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl.h>

namespace Engine {

class WindowDX final {
public:
	static constexpr uint32_t kW = 1280;
	static constexpr uint32_t kH = 720;
	static constexpr uint32_t kBackBufferCount = 2;

public:
	bool Initialize(HINSTANCE hInst, int cmdShow, HWND& outHwnd);
	void Shutdown();

	void BeginFrame();
	void EndFrame();

	void WaitGPU(); // nullptr安全
	void WaitIdle() { WaitGPU(); }

	// ---- getters ----
	ID3D12Device* Dev() const { return dev_.Get(); }
	ID3D12GraphicsCommandList* List() const { return list_.Get(); }
	ID3D12CommandQueue* Queue() const { return que_.Get(); }

	ID3D12DescriptorHeap* SRV() const { return srvH_.Get(); }
	UINT SrvInc() const { return srvInc_; }
	UINT FrameIndex() const { return fi_; }

	// Current BackBuffer resource
	ID3D12Resource* GetCurrentBackBufferResource() const;

	// Current RTV (backbuffer)
	D3D12_CPU_DESCRIPTOR_HANDLE GetCurrentRTV() const;

	// Handle utils
	D3D12_CPU_DESCRIPTOR_HANDLE RTV_CPU(int offset) const;
	D3D12_CPU_DESCRIPTOR_HANDLE DSV_CPU(int offset) const;
	D3D12_CPU_DESCRIPTOR_HANDLE SRV_CPU(int offset) const;
	D3D12_GPU_DESCRIPTOR_HANDLE SRV_GPU(int offset) const;

	// ★追加: ImGui初期化用にウィンドウハンドルを取得する
	HWND GetHwnd() const { return hwnd_; }

private:
	bool InitWindow_(HINSTANCE hInst, int cmdShow, HWND& outHwnd);
	bool InitDX_();
	bool CreateSwapchain_();
	bool CreateRTVDSV_();
	bool CreateCommand_();
	bool CreateFence_();

private:
	// Window
	HWND hwnd_ = nullptr;
	HINSTANCE hInst_ = nullptr;
	WNDCLASSEX wc_{};

	// DX12
	Microsoft::WRL::ComPtr<IDXGIFactory7> factory_;
	Microsoft::WRL::ComPtr<ID3D12Device> dev_;
	Microsoft::WRL::ComPtr<ID3D12CommandQueue> que_;
	Microsoft::WRL::ComPtr<ID3D12CommandAllocator> alloc_;
	Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> list_;
	Microsoft::WRL::ComPtr<IDXGISwapChain4> swap_;

	Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> rtvH_;
	Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> dsvH_;
	Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> srvH_;

	Microsoft::WRL::ComPtr<ID3D12Resource> back_[kBackBufferCount];
	Microsoft::WRL::ComPtr<ID3D12Resource> depth_;

	// Fence
	Microsoft::WRL::ComPtr<ID3D12Fence> fence_;
	UINT64 fenceVal_ = 0;
	HANDLE fev_ = nullptr;

	UINT rtvInc_ = 0;
	UINT dsvInc_ = 0;
	UINT srvInc_ = 0;

	UINT fi_ = 0; // frame index
	D3D12_VIEWPORT vp_{};
	D3D12_RECT sc_{};
};

} // namespace Engine