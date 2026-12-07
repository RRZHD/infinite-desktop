#pragma once
#include "xr/Platform.h"

struct RoomPose {
    XMFLOAT3 position{};
    XMFLOAT4 orientation{0,0,0,1};
    // Intrinsics relative to display size for the common (mirrored) eye view.
    float fx{}, fy{}, cx{}, cy{};
    uint64_t timestamp{};
    int features[2]{};
};
struct RoomRay { XMFLOAT3 origin{}, direction{}; };
struct RoomSheet { XMFLOAT3 origin{}, right{}, down{}; };

inline XMFLOAT3 RoomVector(FXMVECTOR v) { XMFLOAT3 a; XMStoreFloat3(&a,v); return a; }
inline RoomRay RoomSight(const RoomPose& p,float u,float v) {
    auto local=XMVector3Normalize(XMVectorSet((u-p.cx)/p.fx,(p.cy-v)/p.fy,-1,0));
    return {p.position,RoomVector(XMVector3Rotate(local,XMLoadFloat4(&p.orientation)))};
}
inline bool RoomDistance(RoomRay a, RoomRay b, XMFLOAT3& result) {
    auto d=XMLoadFloat3(&a.direction), e=XMLoadFloat3(&b.direction);
    auto delta=XMLoadFloat3(&b.origin)-XMLoadFloat3(&a.origin);
    auto dot=[](FXMVECTOR x,FXMVECTOR y) {return XMVectorGetX(XMVector3Dot(x,y));};
    float c=dot(d,e), den=1-c*c;
    if (den<0.0025f || dot(delta,delta)<0.0064f) return false;
    float t=(dot(d,delta)-c*dot(e,delta))/den, s=c*t-dot(e,delta);
    if (!(t>0.15f && s>0.15f && t<20 && s<20)) return false;
    auto first=XMLoadFloat3(&a.origin)+t*d, second=XMLoadFloat3(&b.origin)+s*e;
    if (dot(first-second,first-second)>0.0025f) return false;
    result=RoomVector((first+second)*0.5f); return true;
}
inline RoomSheet RoomPanel(const RoomPose& p, XMFLOAT3 point,float metresX,float metresY,float u,float v) {
    auto q=XMLoadFloat4(&p.orientation);
    auto x=XMVector3Rotate(XMVectorSet(metresX,0,0,0),q);
    auto y=XMVector3Rotate(XMVectorSet(0,-metresY,0,0),q);
    return {RoomVector(XMLoadFloat3(&point)-u*x-v*y),RoomVector(x),RoomVector(y)};
}
inline bool RoomIntersect(const RoomSheet& panel,const RoomRay& ray,float& u,float& v,float& depth) {
    auto x=XMLoadFloat3(&panel.right),y=XMLoadFloat3(&panel.down),n=XMVector3Normalize(XMVector3Cross(x,y));
    auto d=XMLoadFloat3(&ray.direction), delta=XMLoadFloat3(&panel.origin)-XMLoadFloat3(&ray.origin);
    float den=XMVectorGetX(XMVector3Dot(n,d));
    if (den<0.001f) return false;
    depth=XMVectorGetX(XMVector3Dot(n,delta))/den;
    if (depth<=0.04f) return false;
    auto hit=depth*d-delta;
    u=XMVectorGetX(XMVector3Dot(x,hit))/XMVectorGetX(XMVector3LengthSq(x));
    v=XMVectorGetX(XMVector3Dot(y,hit))/XMVectorGetX(XMVector3LengthSq(y));
    return std::isfinite(u) && std::isfinite(v);
}
// Homogeneous pixel projection, arranged for Direct2D's row-vector convention.
inline XMFLOAT4X4 RoomProjection(const RoomSheet& sheet,const RoomPose& p,float w,float h) {
    auto inv=XMQuaternionConjugate(XMLoadFloat4(&p.orientation));
    auto row=[&](FXMVECTOR a) {
        auto q=RoomVector(XMVector3Rotate(a,inv));
        return XMVectorSet(w*(p.fx*q.x-p.cx*q.z),h*(-p.fy*q.y-p.cy*q.z),0,-q.z);
    };
    XMMATRIX m(row(XMLoadFloat3(&sheet.right)), row(XMLoadFloat3(&sheet.down)),XMVectorSet(0,0,1,0),
               row(XMLoadFloat3(&sheet.origin)-XMLoadFloat3(&p.position)));
    XMFLOAT4X4 out; XMStoreFloat4x4(&out,m); return out;
}
