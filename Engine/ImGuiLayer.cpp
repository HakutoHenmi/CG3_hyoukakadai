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

static void DrawFolderIcon(const ImVec2& pMin, const ImVec2& pMax) {
	ImDrawList* drawList = ImGui::GetWindowDrawList();
	float w = pMax.x - pMin.x;
	float h = pMax.y - pMin.y;
	ImU32 colBody = IM_COL32(220, 180, 70, 255);
	ImU32 colTab = IM_COL32(200, 160, 60, 255);
	ImU32 colShadow = IM_COL32(0, 0, 0, 40);
	float tabW = w * 0.4f;
	float tabH = h * 0.2f;
	drawList->AddRectFilled(pMin, ImVec2(pMin.x + tabW, pMin.y + tabH + 2), colTab, 2.0f);
	ImVec2 bodyMin = ImVec2(pMin.x, pMin.y + tabH);
	drawList->AddRectFilled(ImVec2(bodyMin.x + 1, bodyMin.y + 1), ImVec2(pMax.x + 1, pMax.y + 1), colShadow, 3.0f);
	drawList->AddRectFilled(bodyMin, pMax, colBody, 3.0f);
}

static void DrawTreeRecursive(const std::filesystem::path& path, std::string& currentSelection) {
	namespace fs = std::filesystem;
	std::string label = path.filename().string();
	if (label.empty())
		label = path.string();
	ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick | ImGuiTreeNodeFlags_SpanAvailWidth;
	if (fs::equivalent(path, currentSelection))
		flags |= ImGuiTreeNodeFlags_Selected;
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
	if (!hasSubDir)
		flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
	bool isOpen = ImGui::TreeNodeEx(path.string().c_str(), flags, "");
	if (ImGui::IsItemClicked())
		currentSelection = NormalizePath(path.string());
	ImGui::SameLine();
	float iconSize = ImGui::GetTextLineHeight();
	ImVec2 p = ImGui::GetCursorScreenPos();
	DrawFolderIcon(p, ImVec2(p.x + iconSize * 1.2f, p.y + iconSize));
	ImGui::SetCursorScreenPos(ImVec2(p.x + iconSize * 1.4f, p.y));
	ImGui::TextUnformatted(label.c_str());
	if (isOpen) {
		if (hasSubDir) {
			try {
				for (const auto& entry : fs::directory_iterator(path)) {
					if (entry.is_directory())
						DrawTreeRecursive(entry.path(), currentSelection);
				}
			} catch (...) {
			}
		}
		if (hasSubDir)
			ImGui::TreePop();
	}
}

bool ImGuiLayer::Initialize(
    HWND hwnd, WindowDX& dx, ID3D12DescriptorHeap* srvHeap, D3D12_CPU_DESCRIPTOR_HANDLE fontCpuHandle, D3D12_GPU_DESCRIPTOR_HANDLE fontGpuHandle, float jpFontSize, const char* jpFontPath) {
	(void)dx;
	(void)jpFontSize;
	(void)jpFontPath;
	if (fontGpuHandle.ptr == 0)
		return false;
	IMGUI_CHECKVERSION();
	ImGui::CreateContext();
	ImGuiIO& io = ImGui::GetIO();
	io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
	ImGui::StyleColorsDark();
	ImGuiStyle& style = ImGui::GetStyle();
	style.WindowRounding = 0.0f;
	style.FrameRounding = 3.0f;
	style.GrabRounding = 3.0f;
	style.Colors[ImGuiCol_WindowBg] = ImVec4(0.15f, 0.15f, 0.15f, 1.0f);
	style.Colors[ImGuiCol_Header] = ImVec4(0.2f, 0.2f, 0.2f, 1.0f);
	style.Colors[ImGuiCol_HeaderHovered] = ImVec4(0.26f, 0.59f, 0.98f, 0.8f);
	style.Colors[ImGuiCol_HeaderActive] = ImVec4(0.26f, 0.59f, 0.98f, 1.0f);
	style.Colors[ImGuiCol_Button] = ImVec4(0.25f, 0.25f, 0.25f, 1.0f);
	srvHeap_ = srvHeap;
	fontDefault_ = io.Fonts->AddFontDefault();
	if (!ImGui_ImplWin32_Init(hwnd))
		return false;
	if (!ImGui_ImplDX12_Init(dx.Dev(), WindowDX::kBackBufferCount, DXGI_FORMAT_R8G8B8A8_UNORM, srvHeap_, fontCpuHandle, fontGpuHandle))
		return false;
	{
		unsigned char* pixels;
		int width, height;
		io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
	}
	ImGui_ImplDX12_CreateDeviceObjects();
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

	ImGuiViewport* viewport = ImGui::GetMainViewport();
	ImGui::SetNextWindowPos(viewport->Pos);
	ImGui::SetNextWindowSize(viewport->Size);
	ImGui::SetNextWindowViewport(viewport->ID);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
	ImGuiWindowFlags window_flags = ImGuiWindowFlags_MenuBar | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize |
	                                ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus;
	ImGui::Begin("DockSpace Base", nullptr, window_flags);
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
		if (ImGui::BeginMenu("GameObject")) {
			if (ImGui::MenuItem("Create Cube"))
				world->CreateObject(Game::ObjectType::Cube, {0, 0, 0});
			if (ImGui::MenuItem("Create Sphere"))
				world->CreateObject(Game::ObjectType::Ball, {0, 0, 0});
			ImGui::Separator();
			if (ImGui::MenuItem("Create Directional Light"))
				world->CreateObject(Game::ObjectType::DirectionalLight, {0, 5, 0});
			if (ImGui::MenuItem("Create Point Light"))
				world->CreateObject(Game::ObjectType::PointLight, {0, 2, 0});
			if (ImGui::MenuItem("Create Spot Light"))
				world->CreateObject(Game::ObjectType::SpotLight, {0, 5, 0});
			// Area Light
			if (ImGui::MenuItem("Create Area Light"))
				world->CreateObject(Game::ObjectType::AreaLight, {0, 5, 0});
			ImGui::EndMenu();
		}
		ImGui::EndMenuBar();
	}
	ImGui::End();

	// Assets
	ImGui::Begin("Assets");
	{
		namespace fs = std::filesystem;
		if (!fs::exists(currentDir_) || !fs::is_directory(currentDir_))
			currentDir_ = "Resources";
		ImGui::Columns(2, "ProjectLayout", true);
		static bool initWidth = true;
		if (initWidth) {
			ImGui::SetColumnWidth(0, 200.0f);
			initWidth = false;
		}
		if (ImGui::GetColumnIndex() == 0) {
			ImGui::BeginChild("TreePane", ImVec2(0, 0), false, ImGuiWindowFlags_HorizontalScrollbar);
			DrawTreeRecursive("Resources", currentDir_);
			ImGui::EndChild();
		}
		ImGui::NextColumn();
		if (ImGui::GetColumnIndex() == 1) {
			ImGui::BeginChild("FilePane", ImVec2(0, 0), false);
			ImGui::TextColored(ImVec4(0.7f, 0.7f, 0.7f, 1.0f), "%s", currentDir_.c_str());
			ImGui::Separator();
			float cellSize = 74.0f;
			int columnCount = (int)(ImGui::GetContentRegionAvail().x / cellSize);
			if (columnCount < 1)
				columnCount = 1;
			int currentColumn = 0;
			for (const auto& entry : fs::directory_iterator(currentDir_)) {
				const auto& path = entry.path();
				std::string filename = path.filename().string();
				ImGui::PushID(filename.c_str());
				ImGui::BeginGroup();
				bool isDir = entry.is_directory();
				std::string ext = path.extension().string();
				for (auto& c : ext)
					c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
				bool isModel = (ext == ".obj" || ext == ".glb" || ext == ".gltf");
				bool isImg = (ext == ".png" || ext == ".jpg" || ext == ".bmp");
				ImVec2 cursorStart = ImGui::GetCursorScreenPos();
				ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
				if (ImGui::Button("##Item", ImVec2(64, 84))) {
					if (isDir)
						currentDir_ = NormalizePath(path.string());
				}
				ImGui::PopStyleColor();
				if (isModel && ImGui::BeginDragDropSource(ImGuiDragDropFlags_None)) {
					std::string relPath = fs::relative(path, "Resources").string();
					relPath = NormalizePath(relPath);
					char nameBuf[256];
					strcpy_s(nameBuf, relPath.c_str());
					ImGui::SetDragDropPayload("DND_FILE_OBJ", nameBuf, sizeof(nameBuf));
					ImGui::Text("Placing %s", filename.c_str());
					ImGui::EndDragDropSource();
				}
				ImDrawList* drawList = ImGui::GetWindowDrawList();
				ImVec2 iMin = {cursorStart.x + 10, cursorStart.y + 10};
				ImVec2 iMax = {cursorStart.x + 54, cursorStart.y + 54};
				if (isDir)
					DrawFolderIcon(iMin, iMax);
				else if (isModel) {
					drawList->AddRectFilled(iMin, iMax, IM_COL32(80, 140, 240, 255), 4.0f);
					drawList->AddText(ImVec2(iMin.x + 5, iMin.y + 15), IM_COL32(255, 255, 255, 200), "3D");
				} else if (isImg) {
					drawList->AddRectFilled(iMin, iMax, IM_COL32(180, 100, 220, 255), 4.0f);
					drawList->AddText(ImVec2(iMin.x + 5, iMin.y + 15), IM_COL32(255, 255, 255, 200), "IMG");
				} else {
					drawList->AddRectFilled(iMin, iMax, IM_COL32(180, 180, 180, 255), 4.0f);
				}
				ImGui::SetCursorScreenPos(ImVec2(cursorStart.x, cursorStart.y + 64));
				std::string showName = (filename.length() > 9) ? filename.substr(0, 7) + ".." : filename;
				ImGui::Text("%s", showName.c_str());
				ImGui::EndGroup();
				ImGui::PopID();
				currentColumn++;
				if (currentColumn < columnCount)
					ImGui::SameLine();
				else
					currentColumn = 0;
			}
			ImGui::EndChild();
		}
		ImGui::Columns(1);
	}
	ImGui::End();

	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
	ImGui::Begin("Game Scene");
	{
		ImVec2 size = ImGui::GetContentRegionAvail();
		if (sceneTextureHandle.ptr != 0)
			ImGui::Image((ImTextureID)sceneTextureHandle.ptr, size);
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

			Game::ObjectType type = (Game::ObjectType)obj.type;
			bool isLight = (type == Game::ObjectType::DirectionalLight || type == Game::ObjectType::PointLight || type == Game::ObjectType::SpotLight || type == Game::ObjectType::AreaLight);

			if (isLight) {
				if (ImGui::CollapsingHeader("Light Settings", ImGuiTreeNodeFlags_DefaultOpen)) {
					ImGui::ColorEdit3("Light Color", &obj.color.x);
					ImGui::DragFloat("Intensity", &obj.lightIntensity, 0.1f, 0.0f, 1000.0f);

					if (type != Game::ObjectType::DirectionalLight) {
						ImGui::DragFloat("Range", &obj.lightRange, 0.1f, 0.1f, 1000.0f);
						ImGui::Text("Attenuation");
						ImGui::DragFloat3("(Const, Lin, Quad)", &obj.lightAtten.x, 0.001f, 0.0f, 2.0f);
					}

					if (type == Game::ObjectType::SpotLight) {
						float innerDeg = DirectX::XMConvertToDegrees(acosf(obj.lightInnerCos));
						float outerDeg = DirectX::XMConvertToDegrees(acosf(obj.lightOuterCos));
						bool changed = false;
						changed |= ImGui::DragFloat("Inner Angle", &innerDeg, 1.0f, 0.0f, 180.0f);
						changed |= ImGui::DragFloat("Outer Angle", &outerDeg, 1.0f, 0.0f, 180.0f);
						if (changed) {
							if (innerDeg > outerDeg)
								innerDeg = outerDeg;
							obj.lightInnerCos = cosf(DirectX::XMConvertToRadians(innerDeg));
							obj.lightOuterCos = cosf(DirectX::XMConvertToRadians(outerDeg));
						}
					}
					// AreaLight用サイズUI
					if (type == Game::ObjectType::AreaLight) {
						bool szChanged = ImGui::DragFloat2("Size (W, H)", &obj.lightSize.x, 0.1f, 0.1f, 100.0f);
						if (szChanged) {
							obj.transform.scale = {obj.lightSize.x, obj.lightSize.y, 0.1f};
						}
					}
				}
			} else {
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

					ImGui::Separator();
					ImGui::Text("Texture Settings");

					// サンプラー設定の切り替えUI
					int currentMode = Renderer::GetInstance()->GetMeshAddressMode(obj.meshHandle);
					int newMode = currentMode;
					ImGui::RadioButton("Wrap (Repeat)", &newMode, 0);
					ImGui::SameLine();
					ImGui::RadioButton("Clamp (Stretch)", &newMode, 1);
					if (newMode != currentMode) {
						Renderer::GetInstance()->SetMeshAddressMode(obj.meshHandle, newMode);
					}

					// ★追加: UV Tiling UI
					// これがないとUVが1.0のままなのでWrap/Clampの違いが見えません
					Vector2 uvScale = Renderer::GetInstance()->GetMeshUVScale(obj.meshHandle);
					if (ImGui::DragFloat2("UV Tiling", &uvScale.x, 0.1f, 0.1f, 100.0f)) {
						Renderer::GetInstance()->SetMeshUVScale(obj.meshHandle, uvScale);
					}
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