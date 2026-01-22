#pragma once
#include "../../Engine/GameObject.h"
#include "../../Engine/Renderer.h"
#include "../ObjectTypes.h"
#include <map> // ★追加
#include <string>
#include <vector>

namespace Game {

class World {
public:
	void Initialize(Engine::Renderer* renderer);
	void Draw(Engine::Renderer* renderer);

	void Save(const std::string& filename);
	void Load(const std::string& filename);

	// 通常の作成
	void CreateObject(Game::ObjectType type, const Engine::Vector3& pos);

	// ★追加: ファイルパスを指定してオブジェクトを作成
	void CreateObjectFromFile(const std::string& objFileName, const Engine::Vector3& pos);

	// 削除
	void DeleteObject(Engine::GameObject* ptr);

	// 複製
	Engine::GameObject* DuplicateObject(Engine::GameObject* src);

	// レイキャスト
	Engine::GameObject* CastRay(const Engine::Vector3& origin, const Engine::Vector3& dir, float& hitDist);

	std::vector<Engine::GameObject>& GetObjects() { return objects_; }

	uint32_t GetCubeMesh() const { return cubeMesh_; }
	uint32_t GetSlopeMesh() const { return ballMesh_; }
	uint32_t GetBallMesh() const { return ballMesh_; }
	uint32_t GetLongFloorMesh() const { return longFloorMesh_; }

	// ★追加: 任意のOBJファイルのメッシュハンドルを取得（ロード済みならキャッシュを返す）
	uint32_t GetMeshHandleFromFile(const std::string& filename);

private:
	Engine::Renderer* renderer_ = nullptr; // ★追加: メッシュロード用に保持
	std::vector<Engine::GameObject> objects_;

	uint32_t cubeMesh_ = 0;
	uint32_t ballMesh_ = 0;
	uint32_t longFloorMesh_ = 0;
	uint32_t checkTex_ = 0;

	// ★追加: メッシュのキャッシュ (ファイル名 -> ハンドル)
	std::map<std::string, uint32_t> meshCache_;
};

} // namespace Game