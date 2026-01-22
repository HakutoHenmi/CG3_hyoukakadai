#include "PlayerBall.h"

#include <DirectXMath.h>
#include <algorithm>
#include <cmath>
#include <vector>

// ゲーム固有の型定義をインクルード
#include "../ObjectTypes.h"

using namespace DirectX;

namespace Game {

// ========================================================
//  衝突判定用データ構造とヘルパー関数
// ========================================================

// コライダーの形状データ
struct ColliderData {
	std::vector<XMVECTOR> vertices; // 頂点リスト (ローカル座標)
	std::vector<int> indices;       // 三角形インデックスリスト
};

// オブジェクトのタイプに応じた「形（頂点データ）」を返す関数
static ColliderData GetColliderData(Game::ObjectType type) {
	ColliderData data;

	// 汎用的な箱を作るラムダ関数 (幅, 高さ, 奥行き の半径を指定)
	auto MakeBox = [&](float ex, float ey, float ez) {
		data.vertices = {
		    XMVectorSet(-ex, -ey, -ez, 1), XMVectorSet(ex, -ey, -ez, 1), XMVectorSet(-ex, ey, -ez, 1), XMVectorSet(ex, ey, -ez, 1),
		    XMVectorSet(-ex, -ey, ez, 1),  XMVectorSet(ex, -ey, ez, 1),  XMVectorSet(-ex, ey, ez, 1),  XMVectorSet(ex, ey, ez, 1),
		};
		data.indices = {
		    0, 2, 1, 1, 2, 3, // 前
		    4, 5, 6, 5, 7, 6, // 奥
		    0, 1, 5, 0, 5, 4, // 下
		    2, 6, 7, 2, 7, 3, // 上
		    0, 4, 6, 0, 6, 2, // 左
		    1, 3, 7, 1, 7, 5  // 右
		};
	};

	// タイプごとの形状定義
	switch (type) {
	case Game::ObjectType::Cube:
		MakeBox(1.0f, 1.0f, 1.0f);
		break;

	case Game::ObjectType::Slope:
		data.vertices = {XMVectorSet(-1, -1, -1, 1), XMVectorSet(1, -1, -1, 1), XMVectorSet(-1, -1, 1, 1), XMVectorSet(1, -1, 1, 1), XMVectorSet(-1, 1, 1, 1), XMVectorSet(1, 1, 1, 1)};
		data.indices = {0, 4, 1, 1, 4, 5, 2, 3, 5, 2, 5, 4, 0, 1, 3, 0, 3, 2, 0, 2, 4, 1, 5, 3};
		break;

	case Game::ObjectType::LongFloor:
		MakeBox(15.0f, 1.0f, 1.0f);
		break;

	case Game::ObjectType::Model: // ★追加: 汎用モデルはとりあえず1x1の箱扱いにする
		MakeBox(1.0f, 1.0f, 1.0f);
		break;

	default:
		break;
	}

	return data;
}

// --------------------------------------------------------
// 数学ヘルパー関数群
// --------------------------------------------------------

static float LenSq(const Engine::Vector3& v) { return v.x * v.x + v.y * v.y + v.z * v.z; }

static XMVECTOR ClosestPtPointTriangle(XMVECTOR p, XMVECTOR a, XMVECTOR b, XMVECTOR c) {
	XMVECTOR ab = b - a;
	XMVECTOR ac = c - a;
	XMVECTOR ap = p - a;
	float d1 = XMVectorGetX(XMVector3Dot(ab, ap));
	float d2 = XMVectorGetX(XMVector3Dot(ac, ap));
	if (d1 <= 0.0f && d2 <= 0.0f)
		return a;

	XMVECTOR bp = p - b;
	float d3 = XMVectorGetX(XMVector3Dot(ab, bp));
	float d4 = XMVectorGetX(XMVector3Dot(ac, bp));
	if (d3 >= 0.0f && d4 <= d3)
		return b;

	float vc = d1 * d4 - d3 * d2;
	if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
		float v = d1 / (d1 - d3);
		return a + v * ab;
	}

	XMVECTOR cp = p - c;
	float d5 = XMVectorGetX(XMVector3Dot(ab, cp));
	float d6 = XMVectorGetX(XMVector3Dot(ac, cp));
	if (d6 >= 0.0f && d5 <= d6)
		return c;

	float vb = d5 * d2 - d1 * d6;
	if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
		float w = d2 / (d2 - d6);
		return a + w * ac;
	}

	float va = d3 * d6 - d5 * d4;
	if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
		float w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
		return b + w * (c - b);
	}

	float denom = 1.0f / (va + vb + vc);
	float v = vb * denom;
	float w = vc * denom;
	return a + ab * v + ac * w;
}

// --------------------------------------------------------
// PlayerBall 実装
// --------------------------------------------------------

bool PlayerBall::WasPressed_(int vk) {
	SHORT now = GetAsyncKeyState(vk);
	bool pressed = ((now & 0x8000) != 0) && ((prevKey_[vk] & 0x8000) == 0);
	prevKey_[vk] = now;
	return pressed;
}

void PlayerBall::Initialize(Engine::Renderer* renderer, Engine::Renderer::MeshHandle mesh, Engine::Renderer::TextureHandle tex) {
	renderer_ = renderer;
	mesh_ = mesh;
	tex_ = tex;

	transform_.translate = Engine::Vector3{0.0f, radius_, 0.0f};
	transform_.rotate = Engine::Vector3{0.0f, 0.0f, 0.0f};
	transform_.scale = Engine::Vector3{radius_ * 2.0f, radius_ * 2.0f, radius_ * 2.0f};

	velocity_ = Engine::Vector3{0.0f, 0.0f, 0.0f};
	grounded_ = false;

	for (int i = 0; i < 256; ++i) {
		prevKey_[i] = GetAsyncKeyState(i);
	}
}

void PlayerBall::Reset(const Engine::Vector3& pos) {
	transform_.translate = pos;
	velocity_ = Engine::Vector3{0.0f, 0.0f, 0.0f};
	grounded_ = false;
}

void PlayerBall::Update(const std::vector<Engine::GameObject>& objects) {
	Engine::Vector3 input{0, 0, 0};
	if (IsKeyDown_('W'))
		input.z += 1.0f;
	if (IsKeyDown_('S'))
		input.z -= 1.0f;
	if (IsKeyDown_('D'))
		input.x += 1.0f;
	if (IsKeyDown_('A'))
		input.x -= 1.0f;

	float len = std::sqrt(input.x * input.x + input.z * input.z);
	if (len > 0.0001f) {
		input.x /= len;
		input.z /= len;
	}

	velocity_.x += input.x * moveAccel_;
	velocity_.z += input.z * moveAccel_;

	const float friction = 0.90f;
	velocity_.x *= friction;
	velocity_.z *= friction;

	if (grounded_ && WasPressed_(VK_SPACE)) {
		velocity_.y = jumpSpeed_;
		grounded_ = false;
	}

	velocity_.y -= gravity_;

	float speed = std::sqrt(velocity_.x * velocity_.x + velocity_.y * velocity_.y + velocity_.z * velocity_.z);
	int steps = 1 + (int)(speed / 0.25f);
	if (steps > 20)
		steps = 20;

	float dt = 1.0f / (float)steps;

	grounded_ = false;

	for (int s = 0; s < steps; ++s) {
		transform_.translate.x += velocity_.x * dt;
		transform_.translate.y += velocity_.y * dt;
		transform_.translate.z += velocity_.z * dt;

		const int kInternalIter = 2;
		for (int i = 0; i < kInternalIter; ++i) {
			SolveCollisions_(objects);
		}
	}

	static Engine::Vector3 prevPos = transform_.translate;
	Engine::Vector3 dp = {transform_.translate.x - prevPos.x, 0.0f, transform_.translate.z - prevPos.z};
	prevPos = transform_.translate;

	if (LenSq(dp) > 0.00001f) {
		const float rollScale = 0.35f;
		transform_.rotate.x += dp.z * rollScale;
		transform_.rotate.z -= dp.x * rollScale;
	}
}

void PlayerBall::SolveCollisions_(const std::vector<Engine::GameObject>& objects) {

	XMVECTOR SpherePos = XMLoadFloat3((XMFLOAT3*)&transform_.translate);
	float r = radius_;
	float rSq = r * r;

	for (const auto& obj : objects) {
		XMMATRIX S = XMMatrixScaling(obj.transform.scale.x, obj.transform.scale.y, obj.transform.scale.z);
		XMMATRIX R = XMMatrixRotationRollPitchYaw(obj.transform.rotate.x, obj.transform.rotate.y, obj.transform.rotate.z);
		XMMATRIX T = XMMatrixTranslation(obj.transform.translate.x, obj.transform.translate.y, obj.transform.translate.z);
		XMMATRIX World = S * R * T;

		Game::ObjectType type = static_cast<Game::ObjectType>(obj.type);
		ColliderData colData = GetColliderData(type);

		if (colData.vertices.empty())
			continue;

		std::vector<XMVECTOR> worldVerts = colData.vertices;
		for (auto& v : worldVerts) {
			v = XMVector3TransformCoord(v, World);
		}

		XMVECTOR closestPointTotal = SpherePos;
		float minDistSqTotal = 1e9f;
		bool found = false;

		const auto& indices = colData.indices;
		for (size_t i = 0; i < indices.size(); i += 3) {
			XMVECTOR p0 = worldVerts[indices[i]];
			XMVECTOR p1 = worldVerts[indices[i + 1]];
			XMVECTOR p2 = worldVerts[indices[i + 2]];

			XMVECTOR cp = ClosestPtPointTriangle(SpherePos, p0, p1, p2);
			XMVECTOR diff = SpherePos - cp;
			float dSq = XMVectorGetX(XMVector3LengthSq(diff));

			if (dSq < minDistSqTotal) {
				minDistSqTotal = dSq;
				closestPointTotal = cp;
				found = true;
			}
		}

		if (found && minDistSqTotal < rSq) {
			float dist = std::sqrt(minDistSqTotal);

			XMVECTOR PushDir;
			if (dist < 1.0e-5f) {
				PushDir = XMVectorSet(0, 1, 0, 0);
			} else {
				PushDir = (SpherePos - closestPointTotal) / dist;
			}

			float penetration = r - dist;
			SpherePos += PushDir * penetration;

			Engine::Vector3 normal;
			XMStoreFloat3((XMFLOAT3*)&normal, PushDir);

			float vn = velocity_.x * normal.x + velocity_.y * normal.y + velocity_.z * normal.z;
			if (vn < 0.0f) {
				velocity_.x -= normal.x * vn;
				velocity_.y -= normal.y * vn;
				velocity_.z -= normal.z * vn;
			}

			if (normal.y > 0.5f) {
				grounded_ = true;
			}
		}
	}

	XMStoreFloat3((XMFLOAT3*)&transform_.translate, SpherePos);
}

void PlayerBall::Draw() const {
	if (!renderer_)
		return;
	renderer_->DrawMesh(mesh_, tex_, transform_, color_);
}

} // namespace Game