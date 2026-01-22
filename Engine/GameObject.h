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

	// ★追加: 色 (RGBA)
	Vector4 color = {1.0f, 1.0f, 1.0f, 1.0f};

	// ★追加: テクスチャファイル名 (保存・復元用)
	// 空文字の場合はデフォルトテクスチャを使用
	std::string textureName = "";
};

} // namespace Engine