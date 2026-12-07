#pragma once
#include <DirectXMath.h>
#include <cmath>

// World-up expressed in glasses coordinates gives the screen vertical.
// D2D rotation is clockwise in screen pixels (Y points down).
inline float HorizonDegrees(const DirectX::XMFLOAT4& orientation, float last) {
    using namespace DirectX;
    XMFLOAT3 gravity;
    XMStoreFloat3(&gravity, XMVector3InverseRotate(XMVectorSet(0, 1, 0, 0), XMLoadFloat4(&orientation)));
    if (std::hypot(gravity.x, gravity.y) < 0.05f) return last;
    return XMConvertToDegrees(std::atan2(gravity.x, gravity.y));
}

class RollReference {
    float absolute = 0, neutral = 0;
    bool centerNextPose = false;
public:
    void Recenter() { centerNextPose = true; }
    float Sample(const DirectX::XMFLOAT4& orientation) {
        absolute = HorizonDegrees(orientation, absolute);
        if (centerNextPose) {
            neutral = absolute;
            centerNextPose = false;
        }
        return std::remainder(absolute - neutral, 360.f);
    }
};
