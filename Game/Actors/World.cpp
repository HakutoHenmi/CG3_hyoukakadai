#include "World.h"
#include <algorithm>
#include <cctype>
#include <filesystem> // パス操作用
#include <fstream>
#include <iostream>
#include <limits>
#include <sstream>

#include "../ObjectTypes.h"

namespace Game {

// AABB計算ヘルパー
static void GetObjectAABB(const Engine::GameObject& obj, Engine::Vector3& min, Engine::Vector3& max) {
	Engine::Vector3 s = obj.transform.scale;
	Engine::Vector3 t = obj.transform.translate;
	float ex = std::abs(s.x);
	float ey = std::abs(s.y);
	float ez = std::abs(s.z);
	min = {t.x - ex, t.y - ey, t.z - ez};
	max = {t.x + ex, t.y + ey, t.z + ez};
}

// レイとAABBの交差判定
static bool IntersectRayAABB(const Engine::Vector3& origin, const Engine::Vector3& dir, const Engine::Vector3& min, const Engine::Vector3& max, float& t) {
	float tmin = 0.0f;
	float tmax = std::numeric_limits<float>::infinity();

	if (std::abs(dir.x) < 1e-6) {
		if (origin.x < min.x || origin.x > max.x)
			return false;
	} else {
		float invD = 1.0f / dir.x;
		float t1 = (min.x - origin.x) * invD;
		float t2 = (max.x - origin.x) * invD;
		tmin = (std::max)(tmin, (std::min)(t1, t2));
		tmax = (std::min)(tmax, (std::max)(t1, t2));
	}

	if (std::abs(dir.y) < 1e-6) {
		if (origin.y < min.y || origin.y > max.y)
			return false;
	} else {
		float invD = 1.0f / dir.y;
		float t1 = (min.y - origin.y) * invD;
		float t2 = (max.y - origin.y) * invD;
		tmin = (std::max)(tmin, (std::min)(t1, t2));
		tmax = (std::min)(tmax, (std::max)(t1, t2));
	}

	if (std::abs(dir.z) < 1e-6) {
		if (origin.z < min.z || origin.z > max.z)
			return false;
	} else {
		float invD = 1.0f / dir.z;
		float t1 = (min.z - origin.z) * invD;
		float t2 = (max.z - origin.z) * invD;
		tmin = (std::max)(tmin, (std::min)(t1, t2));
		tmax = (std::min)(tmax, (std::max)(t1, t2));
	}

	if (tmax < tmin)
		return false;
	t = tmin;
	return true;
}

void World::Initialize(Engine::Renderer* renderer) {
	renderer_ = renderer;
	objects_.reserve(4096);

	checkTex_ = renderer->LoadTexture2D("Resources/uvChecker.png");

	// 基本メッシュロード
	cubeMesh_ = GetMeshHandleFromFile("cube/cube.obj");
	ballMesh_ = GetMeshHandleFromFile("Slope/Slope.obj");
	longFloorMesh_ = GetMeshHandleFromFile("LongFloor/LongFloor.obj");

	std::ifstream file("Resources/level_data.csv");
	if (file.good()) {
		Load("Resources/level_data.csv");
	} else {
		CreateObject(Game::ObjectType::Cube, {0, -2, 0});
		objects_.back().name = "Floor";
		objects_.back().transform.scale = {10, 0.1f, 10};
	}
}

uint32_t World::GetMeshHandleFromFile(const std::string& filename) {
	std::string key = filename;
	if (meshCache_.find(key) != meshCache_.end()) {
		return meshCache_[key];
	}

	std::string loadPath = "Resources/" + filename;
	if (!std::filesystem::exists(loadPath)) {
		std::filesystem::path p(filename);
		std::string fallback = "Resources/" + p.filename().string();
		if (std::filesystem::exists(fallback)) {
			loadPath = fallback;
		}
	}

	uint32_t handle = renderer_->LoadObjMesh(loadPath);
	if (handle == 0 && filename != "cube/cube.obj") {
		return cubeMesh_;
	}

	meshCache_[key] = handle;
	return handle;
}

void World::Draw(Engine::Renderer* renderer) {
	for (const auto& obj : objects_) {
		if (obj.isVisible && obj.meshHandle != 0) {
			// ★修正: obj.color を使用して描画
			renderer->DrawMesh(obj.meshHandle, obj.textureHandle, obj.transform, obj.color);
		}
	}
}

void World::CreateObject(Game::ObjectType type, const Engine::Vector3& pos) {
	Engine::GameObject obj;
	obj.transform.translate = pos;
	obj.transform.scale = {1, 1, 1};
	obj.textureHandle = checkTex_;
	obj.type = static_cast<uint32_t>(type);
	// 色とテクスチャ名の初期値はGameObjectのデフォルト(白, 空文字)

	switch (type) {
	case Game::ObjectType::Cube:
		obj.name = "Cube";
		obj.meshHandle = cubeMesh_;
		break;
	case Game::ObjectType::Slope:
		obj.name = "Slope";
		obj.meshHandle = ballMesh_;
		break;
	case Game::ObjectType::LongFloor:
		obj.name = "LongFloor";
		obj.meshHandle = longFloorMesh_;
		break;
	case Game::ObjectType::Ball:
		obj.name = "Ball";
		obj.meshHandle = ballMesh_;
		break;
	default:
		obj.name = "Unknown";
		obj.meshHandle = cubeMesh_;
		break;
	}

	int count = 0;
	std::string baseName = obj.name;
	std::string newName = baseName;
	while (true) {
		bool exists = false;
		for (const auto& o : objects_) {
			if (o.name == newName) {
				exists = true;
				break;
			}
		}
		if (!exists)
			break;
		count++;
		newName = baseName + "_" + std::to_string(count);
	}
	obj.name = newName;
	objects_.push_back(obj);
}

void World::CreateObjectFromFile(const std::string& objFileName, const Engine::Vector3& pos) {
	Engine::GameObject obj;
	obj.transform.translate = pos;
	obj.transform.scale = {1, 1, 1};
	obj.textureHandle = checkTex_;
	obj.type = static_cast<uint32_t>(Game::ObjectType::Model);

	obj.meshHandle = GetMeshHandleFromFile(objFileName);

	std::filesystem::path p(objFileName);
	obj.name = p.stem().string();

	int count = 0;
	std::string baseName = obj.name;
	std::string newName = baseName;
	while (true) {
		bool exists = false;
		for (const auto& o : objects_) {
			if (o.name == newName) {
				exists = true;
				break;
			}
		}
		if (!exists)
			break;
		count++;
		newName = baseName + "_" + std::to_string(count);
	}
	obj.name = newName;
	objects_.push_back(obj);
}

void World::DeleteObject(Engine::GameObject* ptr) {
	if (!ptr)
		return;
	auto it = std::find_if(objects_.begin(), objects_.end(), [ptr](const Engine::GameObject& o) { return &o == ptr; });
	if (it != objects_.end())
		objects_.erase(it);
}

Engine::GameObject* World::CastRay(const Engine::Vector3& origin, const Engine::Vector3& dir, float& hitDist) {
	Engine::GameObject* closestObj = nullptr;
	float minT = std::numeric_limits<float>::infinity();
	Engine::Vector3 min, max;
	for (auto& obj : objects_) {
		if (!obj.isVisible)
			continue;
		GetObjectAABB(obj, min, max);
		float t = 0;
		if (IntersectRayAABB(origin, dir, min, max, t)) {
			if (t < minT) {
				minT = t;
				closestObj = &obj;
			}
		}
	}
	hitDist = minT;
	return closestObj;
}

// セーブ機能
void World::Save(const std::string& filename) {
	std::ofstream ofs(filename);
	if (!ofs)
		return;

	// ヘッダーに Color(R,G,B,A) と TextureName を追加
	ofs << "Name,Type,Tx,Ty,Tz,Rx,Ry,Rz,Sx,Sy,Sz,Cr,Cg,Cb,Ca,TexName\n";

	for (const auto& obj : objects_) {
		ofs << obj.name << "," << obj.type << "," << obj.transform.translate.x << "," << obj.transform.translate.y << "," << obj.transform.translate.z << "," << obj.transform.rotate.x << ","
		    << obj.transform.rotate.y << "," << obj.transform.rotate.z << "," << obj.transform.scale.x << "," << obj.transform.scale.y << "," << obj.transform.scale.z
		    << ","
		    // ★追加: 色とテクスチャ名を出力
		    << obj.color.x << "," << obj.color.y << "," << obj.color.z << "," << obj.color.w << "," << (obj.textureName.empty() ? "DEFAULT" : obj.textureName) << "\n";
	}
}

// ロード機能
void World::Load(const std::string& filename) {
	std::ifstream ifs(filename);
	if (!ifs)
		return;

	objects_.clear();
	std::string line;
	std::getline(ifs, line); // ヘッダ読み飛ばし

	while (std::getline(ifs, line)) {
		std::stringstream ss(line);
		std::string segment;
		std::vector<std::string> seglist;
		while (std::getline(ss, segment, ',')) {
			seglist.push_back(segment);
		}
		if (seglist.size() < 11)
			continue;

		Game::ObjectType type = (Game::ObjectType)std::stoi(seglist[1]);
		Engine::Vector3 t = {std::stof(seglist[2]), std::stof(seglist[3]), std::stof(seglist[4])};

		Engine::GameObject obj;
		obj.transform.translate = t;

		// 共通設定
		obj.textureHandle = checkTex_;
		obj.type = static_cast<uint32_t>(type);
		obj.name = seglist[0];
		obj.transform.rotate = {std::stof(seglist[5]), std::stof(seglist[6]), std::stof(seglist[7])};
		obj.transform.scale = {std::stof(seglist[8]), std::stof(seglist[9]), std::stof(seglist[10])};

		// ★追加: 色の読み込み (互換性のため列数をチェック)
		if (seglist.size() >= 15) {
			obj.color.x = std::stof(seglist[11]);
			obj.color.y = std::stof(seglist[12]);
			obj.color.z = std::stof(seglist[13]);
			obj.color.w = std::stof(seglist[14]);
		}

		// ★追加: テクスチャ名の読み込みとロード
		if (seglist.size() >= 16) {
			std::string texName = seglist[15];
			if (texName != "DEFAULT" && !texName.empty()) {
				obj.textureName = texName;
				// レンダラーを使ってテクスチャをロードし、ハンドルを設定
				// (パスは Resources/ を補完)
				std::string path = "Resources/" + texName;
				uint32_t h = renderer_->LoadTexture2D(path);
				if (h != 0) {
					obj.textureHandle = h;
				}
			}
		}

		// メッシュ割り当て
		if (type == Game::ObjectType::Cube)
			obj.meshHandle = cubeMesh_;
		else if (type == Game::ObjectType::Slope)
			obj.meshHandle = ballMesh_;
		else if (type == Game::ObjectType::LongFloor)
			obj.meshHandle = longFloorMesh_;
		else if (type == Game::ObjectType::Ball)
			obj.meshHandle = ballMesh_;
		else {
			// Modelタイプのメッシュ復元
			std::string estimatedPath = seglist[0];
			size_t under = estimatedPath.find_last_of('_');
			if (under != std::string::npos && std::isdigit(estimatedPath[under + 1])) {
				estimatedPath = estimatedPath.substr(0, under);
			}
			obj.meshHandle = GetMeshHandleFromFile(estimatedPath + ".obj");
		}

		objects_.push_back(obj);
	}
}

Engine::GameObject* World::DuplicateObject(Engine::GameObject* src) {
	if (!src)
		return nullptr;
	Engine::GameObject newObj = *src;

	std::string baseName = src->name;
	std::string copySuffix = "_Copy";
	while (baseName.length() >= copySuffix.length() && baseName.compare(baseName.length() - copySuffix.length(), copySuffix.length(), copySuffix) == 0) {
		baseName = baseName.substr(0, baseName.length() - copySuffix.length());
	}
	std::string rootName = baseName;
	int number = 0;
	size_t lastUnderscore = baseName.find_last_of('_');
	if (lastUnderscore != std::string::npos) {
		std::string numPart = baseName.substr(lastUnderscore + 1);
		if (!numPart.empty() && std::all_of(numPart.begin(), numPart.end(), [](unsigned char c) { return std::isdigit(c); })) {
			try {
				number = std::stoi(numPart);
				rootName = baseName.substr(0, lastUnderscore);
			} catch (...) {
			}
		}
	}
	int newNumber = number + 1;
	std::string candidateName;
	while (true) {
		candidateName = rootName + "_" + std::to_string(newNumber);
		bool exists = false;
		for (const auto& obj : objects_) {
			if (obj.name == candidateName) {
				exists = true;
				break;
			}
		}
		if (!exists)
			break;
		newNumber++;
	}
	newObj.name = candidateName;
	objects_.push_back(newObj);
	return &objects_.back();
}

} // namespace Game