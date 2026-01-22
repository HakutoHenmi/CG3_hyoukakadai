#pragma once
#include <cstdint>

namespace Game {

// ゲーム固有のオブジェクトタイプ定義
enum class ObjectType : uint32_t {
	Cube = 0,
	Slope = 1,
	Ball = 2,
	LongFloor = 3,
	Model = 999, // ★追加: 外部ファイルモデル用
};

} // namespace Game