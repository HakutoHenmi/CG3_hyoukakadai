#include "SelectScene.h"

namespace Game {

void SelectScene::Initialize(Engine::WindowDX*) {
	end_ = false;
	next_.clear();
	for (int i = 0; i < 256; ++i)
		prevKey_[i] = GetAsyncKeyState(i);
}

void SelectScene::Update() {
	// Enter → Game
	if (WasPressed_(VK_RETURN)) {
		end_ = true;
		next_ = "Game";
	}
}

void SelectScene::Draw() {}

} // namespace Game
