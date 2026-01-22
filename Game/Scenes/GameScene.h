#pragma once

#include <Windows.h>
#include <string>
#include <vector>

#include "AABB.h"
#include "Camera.h"
#include "IScene.h"
#include "Renderer.h"
#include "Transform.h"
#include "WindowDX.h"

#include "Actors/World.h"
#include "PlayerBall.h"

// ゲーム固有の型定義を読み込む
#include "../ObjectTypes.h"

namespace Game {

// ギズモの軸定義
enum class GizmoAxis { None, X, Y, Z };

class GameScene final : public Engine::IScene {
public:
	void Initialize(Engine::WindowDX* dx) override;
	void Update() override;
	void Draw() override;

	bool IsEnd() const override { return end_; }
	std::string Next() const override { return next_; }

	World* GetWorld() { return &world_; }

	// 引数を Game::ObjectType に変更
	void SpawnBlockAtNDC(Game::ObjectType type, float ndcX, float ndcY);

	// ★追加: ファイル名指定でスポーン
	void SpawnModelAtNDC(const std::string& filename, float ndcX, float ndcY);

	void EditorUpdate(bool isHovered, float ndcX, float ndcY);

	bool IsEditorMode() const { return isEditorMode_; }

	Engine::GameObject* GetSelectedObject() const { return selectedObject_; }
	void SetSelectedObject(Engine::GameObject* obj) { selectedObject_ = obj; }

private:
	bool WasPressed_(int vk) {
		SHORT now = GetAsyncKeyState(vk);
		bool pressed = ((now & 0x8000) != 0) && ((prevKey_[vk] & 0x8000) == 0);
		prevKey_[vk] = now;
		return pressed;
	}

private:
	Engine::WindowDX* dx_ = nullptr;
	Engine::Renderer* renderer_ = nullptr;
	Engine::Camera camera_{};
	World world_;

	Engine::Renderer::MeshHandle ballMesh_ = 0;
	Engine::Renderer::TextureHandle ballTex_ = 0;
	Engine::Renderer::TextureHandle uvTex_ = 0;
	Engine::Renderer::TextureHandle whiteTex_ = 0;

	PlayerBall player_{};
	Engine::AABB floorAabb_{};

	float camHeight_ = 6.0f;
	float camBack_ = 12.0f;
	float camPitch_ = 0.35f;

	SHORT prevKey_[256]{};
	bool end_ = false;
	std::string next_{};

	bool isEditorMode_ = true;
	Engine::Vector3 debugCamPos_{0, 10, -20};
	Engine::Vector3 debugCamRot_{0.5f, 0, 0};

	Engine::GameObject* draggingObject_ = nullptr;
	Engine::Vector3 dragOffset_{};

	float dragPlaneY_ = 0.0f;

	GizmoAxis hoverAxis_ = GizmoAxis::None;
	GizmoAxis draggingAxis_ = GizmoAxis::None;
	float axisDragOffset_ = 0.0f;

	Engine::GameObject* selectedObject_ = nullptr;
};

} // namespace Game