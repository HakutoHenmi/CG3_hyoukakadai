#pragma once
#include "Camera.h"
#include "Renderer.h"
#include <DirectXMath.h>

namespace Game {

// ホラー向けライトプリセット（暗い環境＋懐中電灯スポット）
class HorrorLighting {
public:
	// 初期値のままでもホラーっぽく見えるプリセット
	void ApplyPreset(Engine::Renderer& r);

	// カメラ位置/前方向から懐中電灯を更新（毎フレーム呼ぶ）
	void UpdateFlashlight(Engine::Renderer& r, const Engine::Camera& cam, bool enable);

	// 調整用（必要なら ImGui などから触る用）
	float ambient = 0.06f;       // 0.03 → 0.06（周辺が少し見える）
	float flashIntensity = 3.2f; // 3.5 → 3.2（眩しすぎ防止）
	float flashRange = 28.0f;    // 18 → 28（届く距離UP）
	float innerDeg = 18.0f;      // 12 → 18（中心の明るい範囲UP）
	float outerDeg = 40.0f;      // 20 → 40（周りが見える＝穴感が消える）
};

} // namespace Game
