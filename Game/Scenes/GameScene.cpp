#include "GameScene.h"
#include "imgui.h"

#include <DirectXMath.h>
#include <algorithm>
#include <cmath>
#include <d3d12.h> // ★追加: 深度クリア用
#include <vector>

#include "../ObjectTypes.h"

namespace Game {

using namespace DirectX;

// -----------------------------------------------------------
//  Math Helpers
// -----------------------------------------------------------

static bool IntersectRayAABB(const XMVECTOR& o, const XMVECTOR& d, const Engine::AABB& box) {
	float tmin = 0.0f;
	float tmax = 100000.0f;

	// X軸
	{
		float invD = 1.0f / XMVectorGetX(d);
		float t1 = (box.min.x - XMVectorGetX(o)) * invD;
		float t2 = (box.max.x - XMVectorGetX(o)) * invD;
		tmin = (std::max)(tmin, (std::min)(t1, t2));
		tmax = (std::min)(tmax, (std::max)(t1, t2));
	}
	// Y軸
	{
		float invD = 1.0f / XMVectorGetY(d);
		float t1 = (box.min.y - XMVectorGetY(o)) * invD;
		float t2 = (box.max.y - XMVectorGetY(o)) * invD;
		tmin = (std::max)(tmin, (std::min)(t1, t2));
		tmax = (std::min)(tmax, (std::max)(t1, t2));
	}
	// Z軸
	{
		float invD = 1.0f / XMVectorGetZ(d);
		float t1 = (box.min.z - XMVectorGetZ(o)) * invD;
		float t2 = (box.max.z - XMVectorGetZ(o)) * invD;
		tmin = (std::max)(tmin, (std::min)(t1, t2));
		tmax = (std::min)(tmax, (std::max)(t1, t2));
	}

	return tmax >= tmin;
}

static float GetClosestPointOnAxis(const XMVECTOR& rayOrigin, const XMVECTOR& rayDir, const XMVECTOR& axisOrigin, const XMVECTOR& axisDir) {
	XMVECTOR w0 = rayOrigin - axisOrigin;
	float a = XMVectorGetX(XMVector3Dot(rayDir, rayDir));
	float b = XMVectorGetX(XMVector3Dot(rayDir, axisDir));
	float c = XMVectorGetX(XMVector3Dot(axisDir, axisDir));
	float d = XMVectorGetX(XMVector3Dot(rayDir, w0));
	float e = XMVectorGetX(XMVector3Dot(axisDir, w0));

	float denom = a * c - b * b;
	if (denom < 1e-5f)
		return 0.0f;

	return (a * e - b * d) / denom;
}

static void GetRayFromNDC(const Engine::Camera& cam, float ndcX, float ndcY, Engine::Vector3& origin, Engine::Vector3& dir) {
	XMMATRIX P = cam.Proj();
	XMMATRIX V = cam.View();
	XMMATRIX InvVP = XMMatrixInverse(nullptr, V * P);
	XMVECTOR n = XMVectorSet(ndcX, ndcY, 0, 1);
	XMVECTOR f = XMVectorSet(ndcX, ndcY, 1, 1);
	XMVECTOR vn = XMVector3TransformCoord(n, InvVP);
	XMVECTOR vf = XMVector3TransformCoord(f, InvVP);
	XMVECTOR vDir = XMVector3Normalize(vf - vn);
	origin = {XMVectorGetX(vn), XMVectorGetY(vn), XMVectorGetZ(vn)};
	dir = {XMVectorGetX(vDir), XMVectorGetY(vDir), XMVectorGetZ(vDir)};
}

// -----------------------------------------------------------
//  GameScene Implementation
// -----------------------------------------------------------

void GameScene::Initialize(Engine::WindowDX* dx) {
	dx_ = dx;
	renderer_ = Engine::Renderer::GetInstance();

	world_.Initialize(renderer_);

	camera_.Initialize();
	const float aspect = (float)Engine::WindowDX::kW / (float)Engine::WindowDX::kH;
	camera_.SetProjection(XMConvertToRadians(60.0f), aspect, 0.1f, 500.0f);

	ballMesh_ = renderer_->LoadObjMesh("Resources/player_ball/ball.obj");
	uvTex_ = renderer_->LoadTexture2D("Resources/uvChecker.png", true);
	ballTex_ = uvTex_;
	whiteTex_ = renderer_->LoadTexture2D("Resources/white1x1.png");

	player_.Initialize(renderer_, ballMesh_, ballTex_);
	player_.Reset(Engine::Vector3{0.0f, 2.0f, 0.0f});

	Update();

	for (int i = 0; i < 256; ++i)
		prevKey_[i] = GetAsyncKeyState(i);
	end_ = false;
	next_.clear();

	debugCamPos_ = {0.0f, 10.0f, -20.0f};
	debugCamRot_ = {0.5f, 0.0f, 0.0f};
	draggingObject_ = nullptr;
	selectedObject_ = nullptr;
	dragPlaneY_ = 0.0f;

	hoverAxis_ = GizmoAxis::None;
	draggingAxis_ = GizmoAxis::None;
}

void GameScene::Update() {
	if (WasPressed_(VK_TAB)) {
		isEditorMode_ = !isEditorMode_;
	}

	if (!isEditorMode_) {
		player_.Update(world_.GetObjects());
		const Engine::Vector3 pNew = player_.GetPosition();
		camera_.SetPosition(pNew.x, pNew.y + camHeight_, pNew.z - camBack_);
		camera_.SetRotation(camPitch_, 0.0f, 0.0f);
		if (pNew.y < -20.0f) {
			end_ = true;
			next_ = "GameOver";
			return;
		}
	}

	if (WasPressed_(VK_ESCAPE)) {
		PostQuitMessage(0);
		return;
	}
}

void GameScene::EditorUpdate(bool isHovered, float ndcX, float ndcY) {
	// カメラレイの作成
	Engine::Vector3 ro, rd;
	GetRayFromNDC(camera_, ndcX, ndcY, ro, rd);
	XMVECTOR rayOrg = XMLoadFloat3((XMFLOAT3*)&ro);
	XMVECTOR rayDir = XMLoadFloat3((XMFLOAT3*)&rd);

	// ----------------------------------------------------
	//  0. ギズモの当たり判定
	// ----------------------------------------------------
	hoverAxis_ = GizmoAxis::None;
	if (selectedObject_ && draggingAxis_ == GizmoAxis::None && draggingObject_ == nullptr) {
		Engine::Vector3 p = selectedObject_->transform.translate;
		float len = 2.0f;
		float thk = 0.2f;

		Engine::AABB boxX;
		boxX.min = {p.x, p.y - thk, p.z - thk};
		boxX.max = {p.x + len, p.y + thk, p.z + thk};

		Engine::AABB boxY;
		boxY.min = {p.x - thk, p.y, p.z - thk};
		boxY.max = {p.x + thk, p.y + len, p.z + thk};

		Engine::AABB boxZ;
		boxZ.min = {p.x - thk, p.y - thk, p.z};
		boxZ.max = {p.x + thk, p.y + thk, p.z + len};

		if (IntersectRayAABB(rayOrg, rayDir, boxX))
			hoverAxis_ = GizmoAxis::X;
		else if (IntersectRayAABB(rayOrg, rayDir, boxY))
			hoverAxis_ = GizmoAxis::Y;
		else if (IntersectRayAABB(rayOrg, rayDir, boxZ))
			hoverAxis_ = GizmoAxis::Z;
	}

	// ----------------------------------------------------
	//  1. 複製 (Ctrl + D)
	// ----------------------------------------------------
	if (WasPressed_('D') && ImGui::GetIO().KeyCtrl) {
		if (selectedObject_) {
			Engine::GameObject* newObj = world_.DuplicateObject(selectedObject_);
			selectedObject_ = newObj;
			draggingObject_ = newObj;

			dragPlaneY_ = newObj->transform.translate.y;

			if (std::abs(rd.y) > 1e-5) {
				float t = (dragPlaneY_ - ro.y) / rd.y;
				if (t > 0) {
					Engine::Vector3 hit = {ro.x + rd.x * t, dragPlaneY_, ro.z + rd.z * t};
					dragOffset_ = newObj->transform.translate - hit;
				}
			} else {
				dragOffset_ = {0, 0, 0};
			}
		}
	}

	// ----------------------------------------------------
	//  2. 左クリック処理 (ギズモ操作 or オブジェクト選択)
	// ----------------------------------------------------
	if (isHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {

		if (hoverAxis_ != GizmoAxis::None) {
			draggingAxis_ = hoverAxis_;

			XMVECTOR axisDir;
			if (draggingAxis_ == GizmoAxis::X)
				axisDir = XMVectorSet(1, 0, 0, 0);
			if (draggingAxis_ == GizmoAxis::Y)
				axisDir = XMVectorSet(0, 1, 0, 0);
			if (draggingAxis_ == GizmoAxis::Z)
				axisDir = XMVectorSet(0, 0, 1, 0);

			XMVECTOR objPos = XMLoadFloat3((XMFLOAT3*)&selectedObject_->transform.translate);
			float t = GetClosestPointOnAxis(rayOrg, rayDir, objPos, axisDir);
			axisDragOffset_ = t;

		} else {
			float dist = 0;
			Engine::GameObject* hitObj = world_.CastRay(ro, rd, dist);
			selectedObject_ = hitObj;

			if (hitObj) {
				draggingObject_ = hitObj;

				dragPlaneY_ = hitObj->transform.translate.y;

				if (std::abs(rd.y) > 1e-5) {
					float t = (dragPlaneY_ - ro.y) / rd.y;
					if (t > 0) {
						Engine::Vector3 planeHit = {ro.x + rd.x * t, dragPlaneY_, ro.z + rd.z * t};
						dragOffset_ = hitObj->transform.translate - planeHit;
					}
				}
			}
		}
	}

	if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
		draggingObject_ = nullptr;
		draggingAxis_ = GizmoAxis::None;
	}

	// ----------------------------------------------------
	//  3. ドラッグ中の処理
	// ----------------------------------------------------

	// A. 軸移動 (XYZ)
	if (draggingAxis_ != GizmoAxis::None && selectedObject_) {
		XMVECTOR axisDir;
		if (draggingAxis_ == GizmoAxis::X)
			axisDir = XMVectorSet(1, 0, 0, 0);
		if (draggingAxis_ == GizmoAxis::Y)
			axisDir = XMVectorSet(0, 1, 0, 0);
		if (draggingAxis_ == GizmoAxis::Z)
			axisDir = XMVectorSet(0, 0, 1, 0);

		XMVECTOR objPos = XMLoadFloat3((XMFLOAT3*)&selectedObject_->transform.translate);
		float currentT = GetClosestPointOnAxis(rayOrg, rayDir, objPos, axisDir);
		float diff = currentT - axisDragOffset_;

		if (draggingAxis_ == GizmoAxis::X)
			selectedObject_->transform.translate.x += diff;
		if (draggingAxis_ == GizmoAxis::Y)
			selectedObject_->transform.translate.y += diff;
		if (draggingAxis_ == GizmoAxis::Z)
			selectedObject_->transform.translate.z += diff;

		selectedObject_->transform.translate.x = std::round(selectedObject_->transform.translate.x);
		selectedObject_->transform.translate.y = std::round(selectedObject_->transform.translate.y);
		selectedObject_->transform.translate.z = std::round(selectedObject_->transform.translate.z);
	}
	// B. 平面移動 (XZ)
	else if (draggingObject_) {
		if (std::abs(rd.y) > 1e-5) {
			float t = (dragPlaneY_ - ro.y) / rd.y;
			if (t > 0) {
				Engine::Vector3 hit = {ro.x + rd.x * t, dragPlaneY_, ro.z + rd.z * t};
				Engine::Vector3 targetPos = hit + dragOffset_;

				draggingObject_->transform.translate.x = std::round(targetPos.x);
				draggingObject_->transform.translate.y = std::round(targetPos.y);
				draggingObject_->transform.translate.z = std::round(targetPos.z);
			}
		}
	}

	// ----------------------------------------------------
	//  4. 右クリックカメラ操作
	// ----------------------------------------------------
	static bool isRotatingCamera = false;
	if (isHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
		float dist = 0;
		Engine::GameObject* hitObj = world_.CastRay(ro, rd, dist);
		bool isCtrl = ImGui::GetIO().KeyCtrl;
		if (isCtrl && hitObj) {
			world_.DeleteObject(hitObj);
			draggingObject_ = nullptr;
			draggingAxis_ = GizmoAxis::None;
			if (selectedObject_ == hitObj)
				selectedObject_ = nullptr;
			isRotatingCamera = false;
		} else {
			isRotatingCamera = true;
		}
	}
	if (ImGui::IsMouseReleased(ImGuiMouseButton_Right))
		isRotatingCamera = false;

	if (isRotatingCamera && ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
		ImVec2 delta = ImGui::GetIO().MouseDelta;
		debugCamRot_.y += delta.x * 0.005f;
		debugCamRot_.x += delta.y * 0.005f;
		Engine::Vector3 forward = {std::sin(debugCamRot_.y), 0, std::cos(debugCamRot_.y)};
		Engine::Vector3 right = {std::cos(debugCamRot_.y), 0, -std::sin(debugCamRot_.y)};
		float speed = 0.5f;
		if (GetAsyncKeyState(VK_SHIFT) & 0x8000)
			speed *= 3.0f;
		if (GetAsyncKeyState('W') & 0x8000) {
			debugCamPos_.x += forward.x * speed;
			debugCamPos_.z += forward.z * speed;
		}
		if (GetAsyncKeyState('S') & 0x8000) {
			debugCamPos_.x -= forward.x * speed;
			debugCamPos_.z -= forward.z * speed;
		}
		if (GetAsyncKeyState('D') & 0x8000) {
			debugCamPos_.x += right.x * speed;
			debugCamPos_.z += right.z * speed;
		}
		if (GetAsyncKeyState('A') & 0x8000) {
			debugCamPos_.x -= right.x * speed;
			debugCamPos_.z -= right.z * speed;
		}
		if (GetAsyncKeyState('E') & 0x8000) {
			debugCamPos_.y += speed;
		}
		if (GetAsyncKeyState('Q') & 0x8000) {
			debugCamPos_.y -= speed;
		}
	}
	camera_.SetPosition(debugCamPos_.x, debugCamPos_.y, debugCamPos_.z);
	camera_.SetRotation(debugCamRot_.x, debugCamRot_.y, 0.0f);
}

void GameScene::Draw() {
	renderer_->SetCamera(camera_);
	world_.Draw(renderer_);
	player_.Draw();

	// グリッド
	if (isEditorMode_) {
		const int kGridSize = 20;
		const float kThickness = 0.02f;
		uint32_t mesh = world_.GetCubeMesh();
		Engine::Vector4 color{0.5f, 0.5f, 0.5f, 1.0f};
		for (int i = -kGridSize; i <= kGridSize; ++i) {
			Engine::Transform tZ;
			tZ.translate = {(float)i, 0.0f, 0.0f};
			tZ.scale = {kThickness, kThickness, (float)kGridSize};
			renderer_->DrawMesh(mesh, whiteTex_, tZ, color);
			Engine::Transform tX;
			tX.translate = {0.0f, 0.0f, (float)i};
			tX.scale = {(float)kGridSize, kThickness, kThickness};
			renderer_->DrawMesh(mesh, whiteTex_, tX, color);
		}
	}

	// ギズモ
	if (selectedObject_ && isEditorMode_) {
		// ★追加: 深度バッファをクリアしてギズモを最前面に描画する
		// これによりオブジェクトに埋もれていても常に見えるようになる
		dx_->List()->ClearDepthStencilView(dx_->DSV_CPU(0), D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);

		Engine::Vector3 pos = selectedObject_->transform.translate;
		float len = 2.0f;
		float thk = 0.05f;

		Engine::Vector4 colX = (hoverAxis_ == GizmoAxis::X || draggingAxis_ == GizmoAxis::X) ? Engine::Vector4{1, 1, 0, 1} : Engine::Vector4{1, 0, 0, 1};
		Engine::Vector4 colY = (hoverAxis_ == GizmoAxis::Y || draggingAxis_ == GizmoAxis::Y) ? Engine::Vector4{1, 1, 0, 1} : Engine::Vector4{0, 1, 0, 1};
		Engine::Vector4 colZ = (hoverAxis_ == GizmoAxis::Z || draggingAxis_ == GizmoAxis::Z) ? Engine::Vector4{1, 1, 0, 1} : Engine::Vector4{0, 0, 1, 1};

		Engine::Transform tX;
		tX.translate = {pos.x + len / 2.0f, pos.y, pos.z};
		tX.scale = {len, thk, thk};
		renderer_->DrawMesh(world_.GetCubeMesh(), whiteTex_, tX, colX);

		Engine::Transform tY;
		tY.translate = {pos.x, pos.y + len / 2.0f, pos.z};
		tY.scale = {thk, len, thk};
		renderer_->DrawMesh(world_.GetCubeMesh(), whiteTex_, tY, colY);

		Engine::Transform tZ;
		tZ.translate = {pos.x, pos.y, pos.z + len / 2.0f};
		tZ.scale = {thk, thk, len};
		renderer_->DrawMesh(world_.GetCubeMesh(), whiteTex_, tZ, colZ);
	}
}

// ★追加: ファイル名指定でスポーン
void GameScene::SpawnModelAtNDC(const std::string& filename, float ndcX, float ndcY) {
	Engine::Vector3 ro, rd;
	GetRayFromNDC(camera_, ndcX, ndcY, ro, rd);
	if (std::abs(rd.y) > 1e-5) {
		float t = -ro.y / rd.y;
		if (t > 0) {
			Engine::Vector3 hit = {ro.x + rd.x * t, 0, ro.z + rd.z * t};
			Engine::Vector3 spawnPos;
			spawnPos.x = std::round(hit.x);
			spawnPos.y = 0.0f;
			spawnPos.z = std::round(hit.z);

			// Worldクラスの新しい関数を呼ぶ
			world_.CreateObjectFromFile(filename, spawnPos);
		}
	}
}

void GameScene::SpawnBlockAtNDC(Game::ObjectType type, float ndcX, float ndcY) {
	Engine::Vector3 ro, rd;
	GetRayFromNDC(camera_, ndcX, ndcY, ro, rd);
	if (std::abs(rd.y) > 1e-5) {
		float t = -ro.y / rd.y;
		if (t > 0) {
			Engine::Vector3 hit = {ro.x + rd.x * t, 0, ro.z + rd.z * t};
			Engine::Vector3 spawnPos;
			spawnPos.x = std::round(hit.x);
			spawnPos.y = 0.0f;
			spawnPos.z = std::round(hit.z);
			world_.CreateObject(type, spawnPos);
		}
	}
}

} // namespace Game