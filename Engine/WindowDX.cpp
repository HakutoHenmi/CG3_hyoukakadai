#include "WindowDX.h"

#include <cassert>
#include <d3d12sdklayers.h>
#include <d3dx12.h>

// ★追加: ドラッグ＆ドロップ用ヘッダ
#include <cctype> // tolower用
#include <filesystem>
#include <shellapi.h>
#include <string>

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")

// ImGuiのメッセージハンドラ
extern LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace Engine {

static LRESULT CALLBACK WndProc(HWND hWnd, UINT msg, WPARAM wp, LPARAM lp) {
	if (ImGui_ImplWin32_WndProcHandler(hWnd, msg, wp, lp)) {
		return true;
	}

	switch (msg) {
	case WM_DESTROY:
		PostQuitMessage(0);
		return 0;

	// ★追加: ファイルドロップの処理
	case WM_DROPFILES: {
		HDROP hDrop = (HDROP)wp;
		UINT count = DragQueryFileA(hDrop, 0xFFFFFFFF, NULL, 0);

		for (UINT i = 0; i < count; i++) {
			char filePath[MAX_PATH];
			DragQueryFileA(hDrop, i, filePath, MAX_PATH);

			std::filesystem::path srcPath(filePath);
			std::string ext = srcPath.extension().string();

			// 小文字変換してチェック (簡易)
			// ★修正: static_cast<char> を追加して警告 C4244 を回避
			for (auto& c : ext) {
				c = static_cast<char>(tolower(c));
			}

			// 対応拡張子ならResourcesフォルダへコピー
			if (ext == ".obj" || ext == ".mtl" || ext == ".gltf" || ext == ".png" || ext == ".jpg") {
				// フォルダがない場合は作成
				if (!std::filesystem::exists("Resources")) {
					std::filesystem::create_directory("Resources");
				}

				std::filesystem::path destPath = "Resources/" + srcPath.filename().string();

				try {
					// 上書きコピー
					std::filesystem::copy_file(srcPath, destPath, std::filesystem::copy_options::overwrite_existing);
				} catch (...) {
					// エラーハンドリング (必要ならログ出力)
				}
			}
		}
		DragFinish(hDrop);
		return 0;
	}

	default:
		return DefWindowProc(hWnd, msg, wp, lp);
	}
}

bool WindowDX::Initialize(HINSTANCE hInst, int cmdShow, HWND& outHwnd) {
	hInst_ = hInst;

	if (!InitWindow_(hInst, cmdShow, outHwnd))
		return false;
	if (!InitDX_())
		return false;

	vp_.TopLeftX = 0;
	vp_.TopLeftY = 0;
	vp_.Width = (float)kW;
	vp_.Height = (float)kH;
	vp_.MinDepth = 0.0f;
	vp_.MaxDepth = 1.0f;

	sc_.left = 0;
	sc_.top = 0;
	sc_.right = (LONG)kW;
	sc_.bottom = (LONG)kH;

	return true;
}

void WindowDX::BeginFrame() {
	alloc_->Reset();
	list_->Reset(alloc_.Get(), nullptr);
}

void WindowDX::EndFrame() {
	auto res = back_[swap_->GetCurrentBackBufferIndex()].Get();
	D3D12_RESOURCE_BARRIER barrier = CD3DX12_RESOURCE_BARRIER::Transition(res, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
	list_->ResourceBarrier(1, &barrier);

	HRESULT hr = list_->Close();
	(void)hr;
	assert(SUCCEEDED(hr));

	ID3D12CommandList* lists[] = {list_.Get()};
	que_->ExecuteCommandLists(1, lists);

	swap_->Present(1, 0);

	WaitGPU();

	fi_ = swap_->GetCurrentBackBufferIndex();
}

void WindowDX::WaitGPU() {
	if (!que_ || !fence_)
		return;

	fenceVal_++;
	que_->Signal(fence_.Get(), fenceVal_);

	if (fence_->GetCompletedValue() < fenceVal_) {
		fence_->SetEventOnCompletion(fenceVal_, fev_);
		WaitForSingleObject(fev_, INFINITE);
	}
}

void WindowDX::Shutdown() {
	WaitGPU();

	if (fev_) {
		CloseHandle(fev_);
		fev_ = nullptr;
	}

	depth_.Reset();
	for (auto& b : back_)
		b.Reset();

	srvH_.Reset();
	dsvH_.Reset();
	rtvH_.Reset();

	list_.Reset();
	alloc_.Reset();
	que_.Reset();
	swap_.Reset();
	fence_.Reset();
	dev_.Reset();
	factory_.Reset();

	if (hwnd_) {
		UnregisterClass(wc_.lpszClassName, hInst_);
		hwnd_ = nullptr;
	}
	hInst_ = nullptr;
}

// ---- Private Init Helpers ----

bool WindowDX::InitWindow_(HINSTANCE hInst, int cmdShow, HWND& outHwnd) {
	wc_.cbSize = sizeof(WNDCLASSEX);
	wc_.lpfnWndProc = WndProc;
	wc_.lpszClassName = L"WindowDX_Class";
	wc_.hInstance = hInst;
	wc_.hCursor = LoadCursor(nullptr, IDC_ARROW);
	wc_.style = CS_VREDRAW | CS_HREDRAW;

	RegisterClassEx(&wc_);

	RECT rc = {0, 0, (LONG)kW, (LONG)kH};
	AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);

	hwnd_ = CreateWindow(wc_.lpszClassName, L"DirectX Game", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left, rc.bottom - rc.top, nullptr, nullptr, hInst, nullptr);

	if (!hwnd_)
		return false;

	// ★追加: ドラッグ＆ドロップを受け入れる設定
	DragAcceptFiles(hwnd_, TRUE);

	ShowWindow(hwnd_, cmdShow);
	UpdateWindow(hwnd_);

	outHwnd = hwnd_;
	return true;
}

bool WindowDX::InitDX_() {
#ifdef _DEBUG
	{
		Microsoft::WRL::ComPtr<ID3D12Debug> debug;
		if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) {
			debug->EnableDebugLayer();
		}
	}
#endif

	if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory_))))
		return false;
	if (FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&dev_))))
		return false;

	if (!CreateCommand_())
		return false;
	if (!CreateSwapchain_())
		return false;
	if (!CreateRTVDSV_())
		return false;
	if (!CreateFence_())
		return false;

	return true;
}

bool WindowDX::CreateSwapchain_() {
	DXGI_SWAP_CHAIN_DESC1 sd{};
	sd.Width = kW;
	sd.Height = kH;
	sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	sd.SampleDesc.Count = 1;
	sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
	sd.BufferCount = kBackBufferCount;
	sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;

	Microsoft::WRL::ComPtr<IDXGISwapChain1> sc;
	if (FAILED(factory_->CreateSwapChainForHwnd(que_.Get(), hwnd_, &sd, nullptr, nullptr, &sc)))
		return false;
	sc.As(&swap_);
	fi_ = swap_->GetCurrentBackBufferIndex();
	return true;
}

bool WindowDX::CreateRTVDSV_() {
	{
		D3D12_DESCRIPTOR_HEAP_DESC d{};
		d.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
		d.NumDescriptors = kBackBufferCount;
		if (FAILED(dev_->CreateDescriptorHeap(&d, IID_PPV_ARGS(&rtvH_))))
			return false;
		rtvInc_ = dev_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

		auto h = rtvH_->GetCPUDescriptorHandleForHeapStart();
		for (UINT i = 0; i < kBackBufferCount; ++i) {
			if (FAILED(swap_->GetBuffer(i, IID_PPV_ARGS(&back_[i]))))
				return false;
			dev_->CreateRenderTargetView(back_[i].Get(), nullptr, h);
			h.ptr += rtvInc_;
		}
	}
	{
		D3D12_DESCRIPTOR_HEAP_DESC d{};
		d.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
		d.NumDescriptors = 1;
		if (FAILED(dev_->CreateDescriptorHeap(&d, IID_PPV_ARGS(&dsvH_))))
			return false;
		dsvInc_ = dev_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);

		D3D12_RESOURCE_DESC rd = CD3DX12_RESOURCE_DESC::Tex2D(DXGI_FORMAT_D32_FLOAT, kW, kH, 1, 1, 1, 0, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);
		D3D12_CLEAR_VALUE c{};
		c.Format = DXGI_FORMAT_D32_FLOAT;
		c.DepthStencil.Depth = 1.0f;

		CD3DX12_HEAP_PROPERTIES hp(D3D12_HEAP_TYPE_DEFAULT);
		if (FAILED(dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_DEPTH_WRITE, &c, IID_PPV_ARGS(&depth_))))
			return false;

		D3D12_DEPTH_STENCIL_VIEW_DESC dsvd{};
		dsvd.Format = DXGI_FORMAT_D32_FLOAT;
		dsvd.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
		dev_->CreateDepthStencilView(depth_.Get(), &dsvd, dsvH_->GetCPUDescriptorHandleForHeapStart());
	}
	{
		D3D12_DESCRIPTOR_HEAP_DESC d{};
		d.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
		d.NumDescriptors = 2048;
		d.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
		if (FAILED(dev_->CreateDescriptorHeap(&d, IID_PPV_ARGS(&srvH_))))
			return false;
		srvInc_ = dev_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
	}
	return true;
}

bool WindowDX::CreateCommand_() {
	if (FAILED(dev_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc_))))
		return false;
	D3D12_COMMAND_QUEUE_DESC qd{};
	qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
	if (FAILED(dev_->CreateCommandQueue(&qd, IID_PPV_ARGS(&que_))))
		return false;
	if (FAILED(dev_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc_.Get(), nullptr, IID_PPV_ARGS(&list_))))
		return false;
	list_->Close();
	return true;
}

bool WindowDX::CreateFence_() {
	if (FAILED(dev_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_))))
		return false;
	fev_ = CreateEvent(nullptr, FALSE, FALSE, nullptr);
	return (fev_ != nullptr);
}

ID3D12Resource* WindowDX::GetCurrentBackBufferResource() const { return back_[swap_->GetCurrentBackBufferIndex()].Get(); }

D3D12_CPU_DESCRIPTOR_HANDLE WindowDX::GetCurrentRTV() const { return RTV_CPU(swap_->GetCurrentBackBufferIndex()); }

D3D12_CPU_DESCRIPTOR_HANDLE WindowDX::RTV_CPU(int offset) const {
	auto h = rtvH_->GetCPUDescriptorHandleForHeapStart();
	h.ptr += (SIZE_T)offset * rtvInc_;
	return h;
}
D3D12_CPU_DESCRIPTOR_HANDLE WindowDX::DSV_CPU(int offset) const {
	auto h = dsvH_->GetCPUDescriptorHandleForHeapStart();
	h.ptr += (SIZE_T)offset * dsvInc_;
	return h;
}
D3D12_CPU_DESCRIPTOR_HANDLE WindowDX::SRV_CPU(int offset) const {
	auto h = srvH_->GetCPUDescriptorHandleForHeapStart();
	h.ptr += (SIZE_T)offset * srvInc_;
	return h;
}
D3D12_GPU_DESCRIPTOR_HANDLE WindowDX::SRV_GPU(int offset) const {
	auto h = srvH_->GetGPUDescriptorHandleForHeapStart();
	h.ptr += (UINT64)offset * srvInc_;
	return h;
}

} // namespace Engine