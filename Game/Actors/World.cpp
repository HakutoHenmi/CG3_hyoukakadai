#include "World.h"
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <sstream>

#include "../ObjectTypes.h"

namespace Game {

using namespace Engine;

// AABB, IntersectRayAABB は省略 (変更なし)
static void GetObjectAABB(const GameObject& obj, Vector3& min, Vector3& max) {
	Vector3 s = obj.transform.scale;
	Vector3 t = obj.transform.translate;
	float ex = std::abs(s.x);
	float ey = std::abs(s.y);
	float ez = std::abs(s.z);
	min = {t.x - ex, t.y - ey, t.z - ez};
	max = {t.x + ex, t.y + ey, t.z + ez};
}
static bool IntersectRayAABB(const Vector3& origin, const Vector3& dir, const Vector3& min, const Vector3& max, float& t) {
	float tmin = 0.0f;
	float tmax = std::numeric_limits<float>::infinity();
	auto CheckAxis = [&](float o, float d, float minVal, float maxVal) -> bool {
		if (std::abs(d) < 1e-6)
			return (o >= minVal && o <= maxVal);
		float invD = 1.0f / d;
		float t1 = (minVal - o) * invD;
		float t2 = (maxVal - o) * invD;
		if (t1 > t2)
			std::swap(t1, t2);
		tmin = (std::max)(tmin, t1);
		tmax = (std::min)(tmax, t2);
		return true;
	};
	if (!CheckAxis(origin.x, dir.x, min.x, max.x))
		return false;
	if (!CheckAxis(origin.y, dir.y, min.y, max.y))
		return false;
	if (!CheckAxis(origin.z, dir.z, min.z, max.z))
		return false;
	if (tmax < tmin)
		return false;
	t = tmin;
	return true;
}

void World::Initialize(Renderer* renderer) {
	renderer_ = renderer;
	objects_.reserve(4096);
	checkTex_ = renderer->LoadTexture2D("Resources/uvChecker.png");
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
		CreateObject(Game::ObjectType::DirectionalLight, {0, 10, 0});
		objects_.back().transform.rotate = {3.14f / 4.0f, 0, 0};
	}
}

uint32_t World::GetMeshHandleFromFile(const std::string& filename) {
	std::string key = filename;
	if (meshCache_.find(key) != meshCache_.end())
		return meshCache_[key];
	std::string loadPath = "Resources/" + filename;
	if (!std::filesystem::exists(loadPath)) {
		std::filesystem::path p(filename);
		std::string fallback = "Resources/" + p.filename().string();
		if (std::filesystem::exists(fallback))
			loadPath = fallback;
	}
	uint32_t handle = renderer_->LoadObjMesh(loadPath);
	if (handle == 0 && filename != "cube/cube.obj")
		return cubeMesh_;
	meshCache_[key] = handle;
	return handle;
}

void World::Draw(Renderer* renderer) {
	Renderer::LightCB cb{};
	cb.ambientColor = {0.1f, 0.1f, 0.1f};
	int dirCount = 0;
	int pointCount = 0;
	int spotCount = 0;
	int areaCount = 0;

	for (const auto& obj : objects_) {
		if (!obj.isVisible)
			continue;
		Game::ObjectType type = (Game::ObjectType)obj.type;
		Vector3 color = {obj.color.x, obj.color.y, obj.color.z};
		color *= obj.lightIntensity;

		if (type == Game::ObjectType::DirectionalLight) {
			if (dirCount < Renderer::kMaxDirLights) {
				Matrix4x4 rotMat = Matrix4x4::MakeRotateXYZMatrix(obj.transform.rotate);
				Vector3 dir = {0, 0, 1};
				dir = TransformNormal(dir, rotMat);
				cb.dirLights[dirCount].direction = dir;
				cb.dirLights[dirCount].color = color;
				cb.dirLights[dirCount].enabled = 1;
				dirCount++;
			}
		} else if (type == Game::ObjectType::PointLight) {
			if (pointCount < Renderer::kMaxPointLights) {
				cb.pointLights[pointCount].position = obj.transform.translate;
				cb.pointLights[pointCount].color = color;
				cb.pointLights[pointCount].range = obj.lightRange;
				cb.pointLights[pointCount].atten = obj.lightAtten;
				cb.pointLights[pointCount].enabled = 1;
				pointCount++;
			}
		} else if (type == Game::ObjectType::SpotLight) {
			if (spotCount < Renderer::kMaxSpotLights) {
				Matrix4x4 rotMat = Matrix4x4::MakeRotateXYZMatrix(obj.transform.rotate);
				Vector3 dir = {0, 0, 1};
				dir = TransformNormal(dir, rotMat);
				cb.spotLights[spotCount].position = obj.transform.translate;
				cb.spotLights[spotCount].direction = dir;
				cb.spotLights[spotCount].color = color;
				cb.spotLights[spotCount].range = obj.lightRange;
				cb.spotLights[spotCount].atten = obj.lightAtten;
				cb.spotLights[spotCount].innerCos = obj.lightInnerCos;
				cb.spotLights[spotCount].outerCos = obj.lightOuterCos;
				cb.spotLights[spotCount].enabled = 1;
				spotCount++;
			}
		}
		// ★追加: AreaLightの処理
		else if (type == Game::ObjectType::AreaLight) {
			if (areaCount < Renderer::kMaxAreaLights) {
				Matrix4x4 rotMat = Matrix4x4::MakeRotateXYZMatrix(obj.transform.rotate);
				Vector3 right = {1, 0, 0};
				right = TransformNormal(right, rotMat);
				Vector3 up = {0, 1, 0};
				up = TransformNormal(up, rotMat);
				Vector3 dir = {0, 0, 1};
				dir = TransformNormal(dir, rotMat);

				cb.areaLights[areaCount].position = obj.transform.translate;
				cb.areaLights[areaCount].color = color;
				cb.areaLights[areaCount].range = obj.lightRange;
				cb.areaLights[areaCount].atten = obj.lightAtten;
				cb.areaLights[areaCount].right = right;
				cb.areaLights[areaCount].halfWidth = obj.lightSize.x * 0.5f; // 幅の半分
				cb.areaLights[areaCount].up = up;
				cb.areaLights[areaCount].halfHeight = obj.lightSize.y * 0.5f; // 高さの半分
				cb.areaLights[areaCount].direction = dir;
				cb.areaLights[areaCount].enabled = 1;
				areaCount++;
			}
		}
	}
	renderer->SetLightCB(cb);
	for (const auto& obj : objects_) {
		if (obj.isVisible && obj.meshHandle != 0) {
			renderer->DrawMesh(obj.meshHandle, obj.textureHandle, obj.transform, obj.color);
		}
	}
}

void World::CreateObject(Game::ObjectType type, const Vector3& pos) {
	GameObject obj;
	obj.transform.translate = pos;
	obj.transform.scale = {1, 1, 1};
	obj.textureHandle = checkTex_;
	obj.type = static_cast<uint32_t>(type);

	// 初期値設定
	if (type == Game::ObjectType::PointLight) {
		obj.lightIntensity = 5.0f;
		obj.lightRange = 20.0f;
		obj.lightAtten = {1.0f, 0.05f, 0.001f};
	} else if (type == Game::ObjectType::SpotLight) {
		obj.lightIntensity = 5.0f;
		obj.lightRange = 30.0f;
		obj.lightAtten = {1.0f, 0.05f, 0.001f};
	} else if (type == Game::ObjectType::AreaLight) {
		obj.lightIntensity = 5.0f;
		obj.lightRange = 20.0f;
		obj.lightAtten = {1.0f, 0.05f, 0.001f};
		obj.lightSize = {4.0f, 2.0f}; // デフォルトサイズ
	}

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
	case Game::ObjectType::DirectionalLight:
		obj.name = "DirectionalLight";
		obj.meshHandle = cubeMesh_;
		obj.transform.scale = {0.5f, 0.5f, 0.5f};
		break;
	case Game::ObjectType::PointLight:
		obj.name = "PointLight";
		obj.meshHandle = cubeMesh_;
		obj.transform.scale = {0.3f, 0.3f, 0.3f};
		break;
	case Game::ObjectType::SpotLight:
		obj.name = "SpotLight";
		obj.meshHandle = cubeMesh_;
		obj.transform.scale = {0.3f, 0.3f, 0.5f};
		break;
	// ★追加
	case Game::ObjectType::AreaLight:
		obj.name = "AreaLight";
		obj.meshHandle = cubeMesh_;
		obj.transform.scale = {obj.lightSize.x, obj.lightSize.y, 0.1f};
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

void World::CreateObjectFromFile(const std::string& objFileName, const Vector3& pos) {
	GameObject obj;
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

void World::DeleteObject(GameObject* ptr) {
	if (!ptr)
		return;
	auto it = std::find_if(objects_.begin(), objects_.end(), [ptr](const GameObject& o) { return &o == ptr; });
	if (it != objects_.end())
		objects_.erase(it);
}

GameObject* World::CastRay(const Vector3& origin, const Vector3& dir, float& hitDist) {
	GameObject* closestObj = nullptr;
	float minT = std::numeric_limits<float>::infinity();
	Vector3 min, max;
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

void World::Save(const std::string& filename) {
	std::ofstream ofs(filename);
	if (!ofs)
		return;
	// Headerに LSizeX, LSizeY を追加
	ofs << "Name,Type,Tx,Ty,Tz,Rx,Ry,Rz,Sx,Sy,Sz,Cr,Cg,Cb,Ca,TexName,LRange,LAx,LAy,LAz,LIn,LOut,LInt,LSx,LSy\n";
	for (const auto& obj : objects_) {
		ofs << obj.name << "," << obj.type << "," << obj.transform.translate.x << "," << obj.transform.translate.y << "," << obj.transform.translate.z << "," << obj.transform.rotate.x << ","
		    << obj.transform.rotate.y << "," << obj.transform.rotate.z << "," << obj.transform.scale.x << "," << obj.transform.scale.y << "," << obj.transform.scale.z << "," << obj.color.x << ","
		    << obj.color.y << "," << obj.color.z << "," << obj.color.w << "," << (obj.textureName.empty() ? "DEFAULT" : obj.textureName) << "," << obj.lightRange << "," << obj.lightAtten.x << ","
		    << obj.lightAtten.y << "," << obj.lightAtten.z << "," << obj.lightInnerCos << "," << obj.lightOuterCos << "," << obj.lightIntensity << "," << obj.lightSize.x << "," << obj.lightSize.y
		    << "\n";
	}
}

void World::Load(const std::string& filename) {
	std::ifstream ifs(filename);
	if (!ifs)
		return;
	objects_.clear();
	std::string line;
	std::getline(ifs, line);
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
		GameObject obj;
		obj.type = (uint32_t)type;
		obj.name = seglist[0];
		obj.textureHandle = checkTex_;
		obj.transform.translate = {std::stof(seglist[2]), std::stof(seglist[3]), std::stof(seglist[4])};
		obj.transform.rotate = {std::stof(seglist[5]), std::stof(seglist[6]), std::stof(seglist[7])};
		obj.transform.scale = {std::stof(seglist[8]), std::stof(seglist[9]), std::stof(seglist[10])};
		if (seglist.size() >= 15)
			obj.color = {std::stof(seglist[11]), std::stof(seglist[12]), std::stof(seglist[13]), std::stof(seglist[14])};
		if (seglist.size() >= 16) {
			std::string texName = seglist[15];
			if (texName != "DEFAULT" && !texName.empty()) {
				obj.textureName = texName;
				uint32_t h = renderer_->LoadTexture2D("Resources/" + texName);
				if (h != 0)
					obj.textureHandle = h;
			}
		}
		if (seglist.size() >= 23) {
			obj.lightRange = std::stof(seglist[16]);
			obj.lightAtten = {std::stof(seglist[17]), std::stof(seglist[18]), std::stof(seglist[19])};
			obj.lightInnerCos = std::stof(seglist[20]);
			obj.lightOuterCos = std::stof(seglist[21]);
			obj.lightIntensity = std::stof(seglist[22]);
		}
		// ★追加: サイズ読み込み
		if (seglist.size() >= 25) {
			obj.lightSize = {std::stof(seglist[23]), std::stof(seglist[24])};
		}

		switch (type) {
		case Game::ObjectType::Cube:
			obj.meshHandle = cubeMesh_;
			break;
		case Game::ObjectType::Slope:
			obj.meshHandle = ballMesh_;
			break;
		case Game::ObjectType::LongFloor:
			obj.meshHandle = longFloorMesh_;
			break;
		case Game::ObjectType::Ball:
			obj.meshHandle = ballMesh_;
			break;
		case Game::ObjectType::DirectionalLight:
		case Game::ObjectType::PointLight:
		case Game::ObjectType::SpotLight:
		case Game::ObjectType::AreaLight:
			obj.meshHandle = cubeMesh_;
			break;
		case Game::ObjectType::Model: {
			std::string estimatedPath = seglist[0];
			size_t under = estimatedPath.find_last_of('_');
			if (under != std::string::npos && std::isdigit(estimatedPath[under + 1]))
				estimatedPath = estimatedPath.substr(0, under);
			if (std::filesystem::exists("Resources/" + estimatedPath + ".glb"))
				obj.meshHandle = GetMeshHandleFromFile(estimatedPath + ".glb");
			else if (std::filesystem::exists("Resources/" + estimatedPath + ".gltf"))
				obj.meshHandle = GetMeshHandleFromFile(estimatedPath + ".gltf");
			else
				obj.meshHandle = GetMeshHandleFromFile(estimatedPath + ".obj");
			break;
		}
		default:
			obj.meshHandle = cubeMesh_;
			break;
		}
		objects_.push_back(obj);
	}
}

GameObject* World::DuplicateObject(GameObject* src) {
	if (!src)
		return nullptr;
	GameObject newObj = *src;
	newObj.name += "_Copy";
	objects_.push_back(newObj);
	return &objects_.back();
}

} // namespace Game