#pragma once
#include "../../Engine/GameObject.h"
#include "../../Engine/Renderer.h"
#include "../ObjectTypes.h"
#include <map>
#include <string>
#include <vector>

namespace Game {

class World {
public:
	void Initialize(Engine::Renderer* renderer);

	// ★変更: ライト情報を収集してレンダラーに送ってから描画する
	void Draw(Engine::Renderer* renderer);

	void Save(const std::string& filename);
	void Load(const std::string& filename);

	void CreateObject(Game::ObjectType type, const Engine::Vector3& pos);
	void CreateObjectFromFile(const std::string& objFileName, const Engine::Vector3& pos);

	void DeleteObject(Engine::GameObject* ptr);
	Engine::GameObject* DuplicateObject(Engine::GameObject* src);
	Engine::GameObject* CastRay(const Engine::Vector3& origin, const Engine::Vector3& dir, float& hitDist);

	std::vector<Engine::GameObject>& GetObjects() { return objects_; }

	uint32_t GetCubeMesh() const { return cubeMesh_; }
	uint32_t GetSlopeMesh() const { return ballMesh_; }
	uint32_t GetBallMesh() const { return ballMesh_; }
	uint32_t GetLongFloorMesh() const { return longFloorMesh_; }
	uint32_t GetMeshHandleFromFile(const std::string& filename);

private:
	Engine::Renderer* renderer_ = nullptr;
	std::vector<Engine::GameObject> objects_;

	uint32_t cubeMesh_ = 0;
	uint32_t ballMesh_ = 0;
	uint32_t longFloorMesh_ = 0;
	uint32_t checkTex_ = 0;

	std::map<std::string, uint32_t> meshCache_;
};

} // namespace Game