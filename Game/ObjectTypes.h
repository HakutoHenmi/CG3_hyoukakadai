#pragma once
#include <cstdint>

namespace Game {

enum class ObjectType : uint32_t {
	Cube = 0,
	Slope = 1,
	Ball = 2,
	LongFloor = 3,
	Model = 999,

	DirectionalLight = 100,
	PointLight = 101,
	SpotLight = 102,
	// ★追加: エリアライト
	AreaLight = 103,
};

} // namespace Game