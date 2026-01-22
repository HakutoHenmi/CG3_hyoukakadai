#include "ImGuiLayer.h"
#include "imgui_impl_dx12.h"
#include "imgui_impl_win32.h"
#include "imgui_internal.h"
#include <algorithm>
#include <cassert>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <string>

#include "../Game/Actors/World.h"
#include "../Game/ObjectTypes.h"
#include "GameScene.h"
#include "Renderer.h"

namespace Engine {

static std::string NormalizePath(const std::string& path) {
	std::string p = path;
	std::replace(p.begin(), p.end(), '\\', '/');
	return p;
}

// -----------------------------------------------------------------------------
// ヘルパー: フォルダーアイコンを描画する関数 (Vector Graphics)
// -----------------------------------------------------------------------------
static void DrawFolderIcon(const ImVec2& pMin, const ImVec2& pMax) {
	ImDrawList* drawList = ImGui::GetWindowDrawList();

	float w = pMax.x - pMin.x;
	float h = pMax.y - pMin.y;

	// 色定義 (Unity風の落ち着いたゴールド)
	ImU32 colBody = IM_COL32(220, 180, 70, 255);
	ImU32 colTab = IM_COL32(200, 160, 60, 255);
	ImU32 colShadow = IM_COL32(0, 0, 0, 40);

	// タブ (背表紙) の部分
	float tabW = w * 0.4f;
	float tabH = h * 0.2f;
	drawList->AddRectFilled(pMin, ImVec2(pMin.x + tabW, pMin.y + tabH + 2), colTab, 2.0f);

	// 本体部分
	ImVec2 bodyMin = ImVec2(pMin.x, pMin.y + tabH);
	// 影 (少し立体感を出す)
	drawList->AddRectFilled(ImVec2(bodyMin.x + 1, bodyMin.y + 1), ImVec2(pMax.x + 1, pMax.y + 1), colShadow, 3.0f);
	// メイン
	drawList->AddRectFilled(bodyMin, pMax, colBody, 3.0f);
}

// -----------------------------------------------------------------------------
// ヘルパー: ディレクトリツリーを再帰的に描画する関数
// -----------------------------------------------------------------------------
static void DrawTreeRecursive(const std::filesystem::path& path, std::string& currentSelection) {
	namespace fs = std::filesystem;

	// フォルダ名を取得
	std::string label = path.filename().string();
	if (label.empty())
		label = path.string();

	// フラグ設定
	// SpanAvailWidth: 横幅いっぱいに判定を持つ
	ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick | ImGuiTreeNodeFlags_SpanAvailWidth;

	// 現在選択中のフォルダならハイライト
	bool isSelected = fs::equivalent(path, currentSelection);
	if (isSelected) {
		flags |= ImGuiTreeNodeFlags_Selected;
	}

	// フォルダ内にサブフォルダがあるかチェック
	bool hasSubDir = false;
	try {
		for (const auto& entry : fs::directory_iterator(path)) {
			if (entry.is_directory()) {
				hasSubDir = true;
				break;
			}
		}
	} catch (...) {
	}

	if (!hasSubDir) {
		flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
	}

	// ★修正: ラベルを空文字にして、アイコンとテキストを自前で描画する
	// これにより "?" マークの問題を回避し、カスタムアイコンを表示できる
	bool isOpen = ImGui::TreeNodeEx(path.string().c_str(), flags, "");

	// クリック判定 (TreeNodeの行全体がクリックされたか)
	if (ImGui::IsItemClicked()) {
		currentSelection = NormalizePath(path.string());
	}

	// --- アイコンとテキストの手動描画 ---
	ImGui::SameLine();

	// アイコン描画位置の計算
	float iconSize = ImGui::GetTextLineHeight();
	ImVec2 p = ImGui::GetCursorScreenPos();

	// アイコン描画
	DrawFolderIcon(p, ImVec2(p.x + iconSize * 1.2f, p.y + iconSize));

	// テキスト位置へ移動して描画
	ImGui::SetCursorScreenPos(ImVec2(p.x + iconSize * 1.4f, p.y));
	ImGui::TextUnformatted(label.c_str());
	// ------------------------------------

	// 子要素の描画
	if (isOpen) {
		if (hasSubDir) {
			try {
				for (const auto& entry : fs::directory_iterator(path)) {
					if (entry.is_directory()) {
						DrawTreeRecursive(entry.path(), currentSelection);
					}
				}
			} catch (...) {
			}
		}
		// Leafでない場合はTreePopが必要
		if (hasSubDir) {
			ImGui::TreePop();
		}
	}
}

// -----------------------------------------------------------------------------
// ImGuiLayer 実装
// -----------------------------------------------------------------------------

bool ImGuiLayer::Initialize(
    HWND hwnd, WindowDX& dx, ID3D12DescriptorHeap* srvHeap, D3D12_CPU_DESCRIPTOR_HANDLE fontCpuHandle, D3D12_GPU_DESCRIPTOR_HANDLE fontGpuHandle, float jpFontSize, const char* jpFontPath) {

	(void)dx;
	(void)jpFontSize;
	(void)jpFontPath;

	if (fontGpuHandle.ptr == 0) {
		assert(false && "ImGui Font GPU Handle is INVALID.");
		return false;
	}

	IMGUI_CHECKVERSION();
	ImGui::CreateContext();
	ImGuiIO& io = ImGui::GetIO();
	io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
	ImGui::StyleColorsDark();

	// スタイル調整 (Unity Dark Theme風)
	ImGuiStyle& style = ImGui::GetStyle();
	style.WindowRounding = 0.0f;
	style.FrameRounding = 3.0f;
	style.GrabRounding = 3.0f;
	style.Colors[ImGuiCol_WindowBg] = ImVec4(0.15f, 0.15f, 0.15f, 1.0f);
	style.Colors[ImGuiCol_Header] = ImVec4(0.2f, 0.2f, 0.2f, 1.0f);
	style.Colors[ImGuiCol_HeaderHovered] = ImVec4(0.26f, 0.59f, 0.98f, 0.8f); // 選択時は青っぽく
	style.Colors[ImGuiCol_HeaderActive] = ImVec4(0.26f, 0.59f, 0.98f, 1.0f);
	style.Colors[ImGuiCol_Button] = ImVec4(0.25f, 0.25f, 0.25f, 1.0f);

	srvHeap_ = srvHeap;
	fontDefault_ = io.Fonts->AddFontDefault();

	if (!ImGui_ImplWin32_Init(hwnd))
		return false;
	if (!ImGui_ImplDX12_Init(dx.Dev(), WindowDX::kBackBufferCount, DXGI_FORMAT_R8G8B8A8_UNORM, srvHeap_, fontCpuHandle, fontGpuHandle))
		return false;

	// フォントテクスチャ生成 (必須)
	{
		unsigned char* pixels;
		int width, height;
		io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
	}

	if (!ImGui_ImplDX12_CreateDeviceObjects())
		return false;

	return true;
}

void ImGuiLayer::NewFrame() {
	ImGui_ImplDX12_NewFrame();
	ImGui_ImplWin32_NewFrame();
	ImGui::NewFrame();
}

void ImGuiLayer::ShowEditorUI(D3D12_GPU_DESCRIPTOR_HANDLE sceneTextureHandle, Game::GameScene* gameScene) {
	Game::World* world = gameScene->GetWorld();
	std::vector<GameObject>& objects = world->GetObjects();

	GameObject* sceneSelected = gameScene->GetSelectedObject();
	if (sceneSelected != nullptr) {
		selectedObjectIndex_ = -1;
		for (int i = 0; i < (int)objects.size(); ++i) {
			if (&objects[i] == sceneSelected) {
				selectedObjectIndex_ = i;
				break;
			}
		}
	} else {
		selectedObjectIndex_ = -1;
	}

	// --- DockSpace ---
	ImGuiViewport* viewport = ImGui::GetMainViewport();
	ImGui::SetNextWindowPos(viewport->Pos);
	ImGui::SetNextWindowSize(viewport->Size);
	ImGui::SetNextWindowViewport(viewport->ID);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
	ImGui::Begin(
	    "DockSpace Base", nullptr,
	    ImGuiWindowFlags_MenuBar | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
	        ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus);
	ImGui::PopStyleVar(3);
	ImGuiID dockspace_id = ImGui::GetID("MyDockSpace");
	ImGui::DockSpace(dockspace_id, ImVec2(0.0f, 0.0f), ImGuiDockNodeFlags_None);

	static bool firstRun = true;
	if (firstRun) {
		firstRun = false;
		ImGui::DockBuilderRemoveNode(dockspace_id);
		ImGui::DockBuilderAddNode(dockspace_id, ImGuiDockNodeFlags_DockSpace);
		ImGui::DockBuilderSetNodeSize(dockspace_id, viewport->Size);

		ImGuiID dock_main_id = dockspace_id;
		ImGuiID dock_right_id = ImGui::DockBuilderSplitNode(dock_main_id, ImGuiDir_Right, 0.25f, nullptr, &dock_main_id);
		ImGuiID dock_left_id = ImGui::DockBuilderSplitNode(dock_main_id, ImGuiDir_Left, 0.2f, nullptr, &dock_main_id);
		ImGuiID dock_bottom_id = ImGui::DockBuilderSplitNode(dock_main_id, ImGuiDir_Down, 0.3f, nullptr, &dock_main_id);

		ImGui::DockBuilderDockWindow("Hierarchy", dock_left_id);
		ImGui::DockBuilderDockWindow("Assets", dock_bottom_id);
		ImGui::DockBuilderDockWindow("Inspector", dock_right_id);
		ImGui::DockBuilderDockWindow("Game Scene", dock_main_id);
		ImGui::DockBuilderFinish(dockspace_id);
	}

	if (ImGui::BeginMenuBar()) {
		if (ImGui::BeginMenu("File")) {
			if (ImGui::MenuItem("Save Level"))
				world->Save("Resources/level_data.csv");
			if (ImGui::MenuItem("Load Level"))
				world->Load("Resources/level_data.csv");
			ImGui::EndMenu();
		}
		ImGui::EndMenuBar();
	}
	ImGui::End();

	// ---------------------------------------------------------
	//  Project Window (Assets)
	// ---------------------------------------------------------
	ImGui::Begin("Assets");
	{
		namespace fs = std::filesystem;
		if (!fs::exists(currentDir_) || !fs::is_directory(currentDir_))
			currentDir_ = "Resources";

		// 2カラムレイアウト
		ImGui::Columns(2, "ProjectLayout", true);

		// --- 左ペイン: フォルダツリー ---
		static bool initWidth = true;
		if (initWidth) {
			ImGui::SetColumnWidth(0, 200.0f);
			initWidth = false;
		}

		if (ImGui::GetColumnIndex() == 0) {
			ImGui::BeginChild("TreePane", ImVec2(0, 0), false, ImGuiWindowFlags_HorizontalScrollbar);
			// ルートフォルダから描画
			DrawTreeRecursive("Resources", currentDir_);
			ImGui::EndChild();
		}

		ImGui::NextColumn();

		// --- 右ペイン: フォルダ中身 (グリッド) ---
		if (ImGui::GetColumnIndex() == 1) {
			ImGui::BeginChild("FilePane", ImVec2(0, 0), false);

			ImGui::TextColored(ImVec4(0.7f, 0.7f, 0.7f, 1.0f), "%s", currentDir_.c_str());
			ImGui::Separator();

			float padding = 10.0f;
			float thumbnailSize = 64.0f;
			float cellSize = thumbnailSize + padding;
			float panelWidth = ImGui::GetContentRegionAvail().x;
			int columnCount = (int)(panelWidth / cellSize);
			if (columnCount < 1)
				columnCount = 1;

			int currentColumn = 0;

			for (const auto& entry : fs::directory_iterator(currentDir_)) {
				const auto& path = entry.path();
				std::string filename = path.filename().string();
				std::string pathStr = NormalizePath(path.string());

				ImGui::PushID(filename.c_str());
				ImGui::BeginGroup();

				bool isDir = entry.is_directory();
				std::string ext = path.extension().string();
				for (auto& c : ext)
					c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

				bool isObj = (ext == ".obj");
				bool isImg = (ext == ".png" || ext == ".jpg" || ext == ".bmp");

				// 透明ボタン (クリック判定用)
				ImVec2 cursorStart = ImGui::GetCursorScreenPos();
				ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
				ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(1, 1, 1, 0.1f));
				ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(1, 1, 1, 0.2f));

				if (ImGui::Button("##Item", ImVec2(thumbnailSize, thumbnailSize + 20))) {
					if (isDir) {
						currentDir_ = pathStr;
					}
				}
				ImGui::PopStyleColor(3);

				// ドラッグ＆ドロップ
				if (isObj && ImGui::BeginDragDropSource(ImGuiDragDropFlags_None)) {
					std::string relPath = fs::relative(path, "Resources").string();
					relPath = NormalizePath(relPath);
					char nameBuf[256];
					strcpy_s(nameBuf, relPath.c_str());
					ImGui::SetDragDropPayload("DND_FILE_OBJ", nameBuf, sizeof(nameBuf));
					ImGui::Text("Placing %s", filename.c_str());
					ImGui::EndDragDropSource();
				}

				// --- グリッドビューのアイコン描画 ---
				ImDrawList* drawList = ImGui::GetWindowDrawList();
				float iconPad = 10.0f;
				ImVec2 iMin = ImVec2(cursorStart.x + iconPad, cursorStart.y + iconPad);
				ImVec2 iMax = ImVec2(cursorStart.x + thumbnailSize - iconPad, cursorStart.y + thumbnailSize - iconPad);

				if (isDir) {
					// 共通化したフォルダーアイコン描画
					DrawFolderIcon(iMin, iMax);
				} else if (isObj) {
					// 3Dモデル (青)
					ImU32 boxCol = IM_COL32(80, 140, 240, 255);
					ImU32 topCol = IM_COL32(120, 180, 255, 255);

					float w = iMax.x - iMin.x;
					float cx = iMin.x + w * 0.5f;
					float cy = iMin.y + w * 0.6f;
					float r = w * 0.4f;
					ImVec2 p[6];
					for (int k = 0; k < 6; k++) {
						float ang = 3.14159f / 6.0f + k * 3.14159f / 3.0f;
						p[k] = ImVec2(cx + cos(ang) * r, cy + sin(ang) * r * 0.9f);
					}
					drawList->AddConvexPolyFilled(p, 6, boxCol);
					ImVec2 top[4] = {ImVec2(cx, cy), p[4], p[5], p[0]};
					drawList->AddConvexPolyFilled(top, 4, topCol);
					drawList->AddText(ImVec2(cx - 10, cy - 5), IM_COL32(255, 255, 255, 200), "3D");
				} else if (isImg) {
					// 画像 (紫)
					ImU32 col = IM_COL32(180, 100, 220, 255);
					drawList->AddRectFilled(iMin, iMax, col, 3.0f);
					drawList->AddText(ImVec2(iMin.x + 5, iMin.y + 15), IM_COL32(255, 255, 255, 200), "IMG");
				} else {
					// その他 (グレー)
					ImU32 col = IM_COL32(180, 180, 180, 255);
					float fold = 10.0f;
					ImVec2 pts[] = {iMin, ImVec2(iMax.x - fold, iMin.y), ImVec2(iMax.x, iMin.y + fold), iMax, ImVec2(iMin.x, iMax.y)};
					drawList->AddConvexPolyFilled(pts, 5, col);
					ImVec2 tri[] = {ImVec2(iMax.x - fold, iMin.y), ImVec2(iMax.x - fold, iMin.y + fold), ImVec2(iMax.x, iMin.y + fold)};
					drawList->AddConvexPolyFilled(tri, 3, IM_COL32(140, 140, 140, 255));
				}

				// ファイル名
				ImGui::SetCursorScreenPos(ImVec2(cursorStart.x, cursorStart.y + thumbnailSize));
				std::string showName = filename;
				if (showName.length() > 9)
					showName = showName.substr(0, 7) + "..";

				float txtW = ImGui::CalcTextSize(showName.c_str()).x;
				float txtX = cursorStart.x + (thumbnailSize - txtW) * 0.5f;
				if (txtX < cursorStart.x)
					txtX = cursorStart.x;

				ImGui::SetCursorScreenPos(ImVec2(txtX, cursorStart.y + thumbnailSize));
				ImGui::Text("%s", showName.c_str());

				ImGui::EndGroup();
				ImGui::PopID();

				currentColumn++;
				if (currentColumn < columnCount) {
					ImGui::SameLine();
				} else {
					currentColumn = 0;
				}
			}

			ImGui::EndChild();
		}

		ImGui::Columns(1);
	}
	ImGui::End();

	// --- Game Scene ---
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
	ImGui::Begin("Game Scene");
	{
		ImVec2 size = ImGui::GetContentRegionAvail();
		if (sceneTextureHandle.ptr != 0)
			ImGui::Image((ImTextureID)sceneTextureHandle.ptr, size);
		else
			ImGui::Text("No Scene Texture");

		if (gameScene->IsEditorMode()) {
			bool isHovered = ImGui::IsItemHovered();
			ImVec2 mousePos = ImGui::GetMousePos();
			ImVec2 winPos = ImGui::GetItemRectMin();
			ImVec2 winSize = ImGui::GetItemRectSize();
			float u = (mousePos.x - winPos.x) / winSize.x;
			float v = (mousePos.y - winPos.y) / winSize.y;
			gameScene->EditorUpdate(isHovered, u * 2.0f - 1.0f, 1.0f - v * 2.0f);
		}

		if (ImGui::BeginDragDropTarget()) {
			ImVec2 mousePos = ImGui::GetMousePos();
			ImVec2 winPos = ImGui::GetItemRectMin();
			ImVec2 winSize = ImGui::GetItemRectSize();
			float u = (mousePos.x - winPos.x) / winSize.x;
			float v = (mousePos.y - winPos.y) / winSize.y;

			if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("DND_BLOCK_TYPE")) {
				Game::ObjectType type = *(const Game::ObjectType*)payload->Data;
				gameScene->SpawnBlockAtNDC(type, u * 2.0f - 1.0f, 1.0f - v * 2.0f);
			}
			if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("DND_FILE_OBJ")) {
				const char* filename = (const char*)payload->Data;
				gameScene->SpawnModelAtNDC(filename, u * 2.0f - 1.0f, 1.0f - v * 2.0f);
			}
			ImGui::EndDragDropTarget();
		}
	}
	ImGui::End();
	ImGui::PopStyleVar();

	// --- Hierarchy ---
	ImGui::Begin("Hierarchy");
	{
		int deleteIndex = -1;
		for (int i = 0; i < (int)objects.size(); ++i) {
			int flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_Leaf;
			if (i == selectedObjectIndex_)
				flags |= ImGuiTreeNodeFlags_Selected;

			bool open = ImGui::TreeNodeEx((void*)(intptr_t)i, flags, objects[i].name.c_str());
			if (ImGui::IsItemClicked()) {
				selectedObjectIndex_ = i;
				gameScene->SetSelectedObject(&objects[i]);
			}
			if (ImGui::BeginPopupContextItem()) {
				if (ImGui::MenuItem("Delete"))
					deleteIndex = i;
				ImGui::EndPopup();
			}
			if (open)
				ImGui::TreePop();
		}
		if (deleteIndex != -1) {
			Engine::GameObject* ptr = &objects[deleteIndex];
			if (gameScene->GetSelectedObject() == ptr)
				gameScene->SetSelectedObject(nullptr);
			objects.erase(objects.begin() + deleteIndex);
			selectedObjectIndex_ = -1;
		}
		if (ImGui::IsMouseDown(0) && ImGui::IsWindowHovered()) {
			selectedObjectIndex_ = -1;
			gameScene->SetSelectedObject(nullptr);
		}
	}
	ImGui::End();

	// --- Inspector ---
	ImGui::Begin("Inspector");
	{
		if (selectedObjectIndex_ >= 0 && selectedObjectIndex_ < (int)objects.size()) {
			GameObject& obj = objects[selectedObjectIndex_];
			char buf[256];
			strcpy_s(buf, obj.name.c_str());
			if (ImGui::InputText("Name", buf, sizeof(buf)))
				obj.name = buf;
			ImGui::Separator();

			if (ImGui::CollapsingHeader("Transform", ImGuiTreeNodeFlags_DefaultOpen)) {
				ImGui::DragFloat3("Position", &obj.transform.translate.x, 0.1f);
				ImGui::DragFloat3("Rotation", &obj.transform.rotate.x, 0.01f);
				ImGui::DragFloat3("Scale", &obj.transform.scale.x, 0.1f);
			}

			if (ImGui::CollapsingHeader("Material", ImGuiTreeNodeFlags_DefaultOpen)) {
				ImGui::ColorEdit4("Color", &obj.color.x);

				std::string currentTex = obj.textureName.empty() ? "(Default)" : obj.textureName;
				if (ImGui::BeginCombo("Texture", currentTex.c_str())) {
					if (ImGui::Selectable("(Default)", obj.textureName.empty())) {
						obj.textureName = "";
						obj.textureHandle = Renderer::GetInstance()->LoadTexture2D("Resources/uvChecker.png");
					}
					namespace fs = std::filesystem;
					if (fs::exists("Resources")) {
						for (const auto& entry : fs::directory_iterator("Resources")) {
							if (!entry.is_regular_file())
								continue;
							std::string fname = entry.path().filename().string();
							std::string ext = entry.path().extension().string();
							for (auto& c : ext)
								c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

							if (ext == ".png" || ext == ".jpg" || ext == ".bmp" || ext == ".tga") {
								bool isSelected = (obj.textureName == fname);
								if (ImGui::Selectable(fname.c_str(), isSelected)) {
									obj.textureName = fname;
									std::string path = "Resources/" + fname;
									uint32_t h = Renderer::GetInstance()->LoadTexture2D(path);
									if (h != 0)
										obj.textureHandle = h;
								}
								if (isSelected)
									ImGui::SetItemDefaultFocus();
							}
						}
					}
					ImGui::EndCombo();
				}
			}
		} else {
			ImGui::Text("No object selected.");
		}
	}
	ImGui::End();
}

void ImGuiLayer::Render(WindowDX& dx) {
	ImGui::Render();
	if (srvHeap_) {
		ID3D12DescriptorHeap* heaps[] = {srvHeap_};
		dx.List()->SetDescriptorHeaps(1, heaps);
	}
	ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), dx.List());
}

void ImGuiLayer::Shutdown() {
	ImGui_ImplDX12_Shutdown();
	ImGui_ImplWin32_Shutdown();
	ImGui::DestroyContext();
	srvHeap_ = nullptr;
}

} // namespace Engine