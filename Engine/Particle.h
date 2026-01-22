#pragma once
#include <string>
#include <vector>

#include "Camera.h"
#include "Matrix4x4.h"
#include "Renderer.h"
#include "Transform.h"
#include "WindowDX.h"

namespace Engine {

struct Particle {
	Vector3 pos{};
	Vector3 vel{};
	Vector3 scale{1, 1, 1};
	Vector4 color{1, 1, 1, 1};
	float life = 1.0f;
	float age = 0.0f;
	bool active = false;
};

class ParticleSystem {
public:
	// texturePath は任意。存在する png を指定してください（例: "Resources/uvChecker.png"）
	void Initialize(
	    Renderer& renderer, WindowDX& dx, size_t maxCount = 1000, const std::string& meshPath = "Resources/plane.obj", const std::string& texturePath = "Resources/uvChecker.png", bool sRGB = true);

	void Update(float dt);
	void Draw(const Camera& cam);

	void Emit(const Vector3& pos, const Vector3& vel, const Vector3& scale, const Vector4& color, float life);

private:
	Renderer* renderer_ = nullptr;

	Renderer::MeshHandle mesh_ = 0;
	Renderer::TextureHandle tex_ = 0;

	std::vector<Particle> particles_;
};

} // namespace Engine
