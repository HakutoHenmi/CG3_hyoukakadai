#include "TitleScene.h"

namespace Game {

void TitleScene::Initialize(Engine::WindowDX*) {
	end_ = false;
	next_.clear();
	for (int i = 0; i < 256; ++i)
		prevKey_[i] = GetAsyncKeyState(i);
}

void TitleScene::Update() {
	// Enter → Select
	if (WasPressed_(VK_RETURN)) {
		end_ = true;
		next_ = "Select";
	}
}

void TitleScene::Draw() {}

} // namespace Game
