#include "HorrorLighting.h"
#include <cmath>

namespace Game {

static Engine::Vector3 ToV3(const DirectX::XMFLOAT3& v) { return Engine::Vector3{v.x, v.y, v.z}; }

static Engine::Vector3 GetCameraForwardWorld(const Engine::Camera& cam) {
	// Camera::View() から前方向を復元（View行列の逆の -Z が前）
	// ※右手系/左手系で符号が変わることがあるので、もし逆ならここを反転してください
	DirectX::XMMATRIX V = cam.View();
	DirectX::XMMATRIX invV = DirectX::XMMatrixInverse(nullptr, V);

	// invV の 3列目(=Z軸) or -Z軸が前方向になることが多い
	DirectX::XMVECTOR zAxis = invV.r[2]; // (zx, zy, zz, 0)
	DirectX::XMFLOAT3 z{};
	DirectX::XMStoreFloat3(&z, zAxis);

	// “前” を -Z とみなす（一般的なFPS）
	DirectX::XMFLOAT3 f{-z.x, -z.y, -z.z};

	// 正規化
	DirectX::XMVECTOR fv = DirectX::XMLoadFloat3(&f);
	fv = DirectX::XMVector3Normalize(fv);
	DirectX::XMStoreFloat3(&f, fv);

	return ToV3(f);
}

void HorrorLighting::ApplyPreset(Engine::Renderer& r) {
	Engine::Renderer::LightCB L{};
	// 超暗い環境光（真っ暗すぎると何も見えないので少しだけ）
	L.ambientColor = Engine::Vector3{ambient, ambient, ambient * 1.1f};

	// とりあえずスポットは OFF（UpdateFlashlight で ON にする）
	L.spot.enabled = 0;

	// “暗い部屋” っぽさ：減衰強め
	L.spot.atten = Engine::Vector3{1.0f, 0.06f, 0.012f}; // 1/(a + b*d + c*d^2)

	r.SetLightCB(L);
}

void HorrorLighting::UpdateFlashlight(Engine::Renderer& r, const Engine::Camera& cam, bool enable) {
	Engine::Renderer::LightCB L = r.GetLightCB(); // 現在値をベースに更新

	// [ADD] ambient を毎フレーム反映（これが無いと FPSScene 側の ambient 調整が効かない）
	L.ambientColor = Engine::Vector3{ambient, ambient, ambient * 1.1f};

	// [ADD] ライトOFF時はスポットを確実に無効化して ambient だけ反映して終了
	if (!enable) {
		L.spot.enabled = 0;
		r.SetLightCB(L);
		return;
	}

	// --- 以降は今まで通り（スポット更新） ---
	auto cp = cam.Position();
	Engine::Vector3 camPos{cp.x, cp.y, cp.z};
	Engine::Vector3 fwd = GetCameraForwardWorld(cam);

	auto DegToRad = [](float d) { return d * 3.1415926535f / 180.0f; };
	float innerCos = std::cosf(DegToRad(innerDeg));
	float outerCos = std::cosf(DegToRad(outerDeg));

	L.spot.enabled = 1u;
	L.spot.position = camPos;

	L.spot.position.x += fwd.x * 0.2f;
	L.spot.position.y += fwd.y * 0.2f;
	L.spot.position.z += fwd.z * 0.2f;

	L.spot.direction = fwd;
	L.spot.range = flashRange;

	L.spot.color = Engine::Vector3{flashIntensity, flashIntensity, flashIntensity * 1.05f};
	L.spot.innerCos = innerCos;
	L.spot.outerCos = outerCos;

	L.spot.atten = Engine::Vector3{1.0f, 0.05f, 0.010f};

	r.SetLightCB(L);
}

} // namespace Game
