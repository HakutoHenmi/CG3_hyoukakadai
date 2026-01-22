#pragma once
#include "Transform.h"
#include <cstdint>
#include <string>

namespace Engine {

struct GameObject {
	std::string name = "Object";
	Transform transform;

	uint32_t meshHandle = 0;
	uint32_t textureHandle = 0;

	uint32_t type = 0;
	bool isVisible = true;

	Vector4 color = {1.0f, 1.0f, 1.0f, 1.0f};
	std::string textureName = "";

	// ライト共通パラメータ
	float lightIntensity = 2.0f;
	float lightRange = 20.0f;
	Vector3 lightAtten = {1.0f, 0.05f, 0.001f};
	float lightInnerCos = 0.98f;
	float lightOuterCos = 0.90f;

	// ★追加: エリアライト用サイズ (x=幅, y=高さ)
	Vector2 lightSize = {2.0f, 2.0f};
};

} // namespace Engine