#pragma once
#include <Windows.h>
#include <vector>

#include "../Engine/GameObject.h"
#include "AABB.h"
#include "Renderer.h"
#include "Transform.h"
#include "hMath.h"

namespace Game {

class PlayerBall final {
public:
	void Initialize(Engine::Renderer* renderer, Engine::Renderer::MeshHandle mesh, Engine::Renderer::TextureHandle tex);
	void Reset(const Engine::Vector3& pos);

	void Update(const std::vector<Engine::GameObject>& objects);

	void Draw() const;

	const Engine::Vector3& GetPosition() const { return transform_.translate; }
	float GetRadius() const { return radius_; }

private:
	bool IsKeyDown_(int vk) const { return (GetAsyncKeyState(vk) & 0x8000) != 0; }
	bool WasPressed_(int vk);

	void SolveCollisions_(const std::vector<Engine::GameObject>& objects);

private:
	Engine::Renderer* renderer_ = nullptr;
	Engine::Renderer::MeshHandle mesh_ = 0;
	Engine::Renderer::TextureHandle tex_ = 0;

	Engine::Transform transform_{};
	Engine::Vector3 velocity_{0, 0, 0};
	Engine::Vector4 color_{1, 1, 1, 1};

	float radius_ = 0.5f;

	// パラメータ
	float moveAccel_ = 0.05f;
	float maxSpeedX_ = 0.5f;
	float maxSpeedZ_ = 0.5f;

	float jumpSpeed_ = 0.6f;
	float gravity_ = 0.035f;

	bool grounded_ = false;
	SHORT prevKey_[256]{};
};

} // namespace Game