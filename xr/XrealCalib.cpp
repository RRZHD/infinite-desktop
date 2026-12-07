#include "xr/XrealCalib.h"
#include <winrt/Windows.Data.Json.h>
using namespace winrt::Windows::Data::Json;
XrealCalib XrealCalib::Parse(const std::string& text) {
    XrealCalib cal;
    try {
        auto root = JsonObject::Parse(winrt::to_hstring(text));
        auto cams = root.GetNamedObject(L"SLAM_camera");
        auto number = [](JsonArray const& a,unsigned i) { return float(a.GetNumberAt(i)); };
        for (int i=0;i<2;++i) {
            auto cam = cams.GetNamedObject(i ? L"device_2" : L"device_1");
            auto& out=cal.slam[i];
            auto res=cam.GetNamedArray(L"resolution"), fc=cam.GetNamedArray(L"fc"), cc=cam.GetNamedArray(L"cc");
            out.w=UINT(number(res,0)); out.h=UINT(number(res,1)); out.fx=number(fc,0); out.fy=number(fc,1);
            out.cx=number(cc,0); out.cy=number(cc,1);
            auto kc=cam.GetNamedArray(L"kc"), p=cam.GetNamedArray(L"imu_p_cam"), q=cam.GetNamedArray(L"imu_q_cam");
            for (int k=0;k<12;++k) out.kc[k]=number(kc,k);
            out.imuPosCam={number(p,0),number(p,1),number(p,2)};
            out.imuRotCamJpl={number(q,0),number(q,1),number(q,2),number(q,3)};
            if (out.fx<=0 || out.fy<=0 || out.w!=480 || out.h!=640) return {};
        }
        cal.slamCount=2;
        auto disp=root.GetNamedObject(L"display");
        auto res=disp.GetNamedArray(L"resolution");
        cal.displayW=UINT(number(res,0)); cal.displayH=UINT(number(res,1));
        for (int i=0;i<2;++i) {
            auto intr=disp.GetNamedArray(i ? L"k_right_display" : L"k_left_display");
            auto& eye=cal.display[i];
            eye.fx=number(intr,0); eye.fy=number(intr,4); eye.cx=number(intr,2); eye.cy=number(intr,5);
            auto rot=disp.GetNamedArray(i ? L"target_q_right_display" : L"target_q_left_display");
            auto pos=disp.GetNamedArray(i ? L"target_p_right_display" : L"target_p_left_display");
            eye.rot={number(rot,0),-number(rot,1),-number(rot,2),number(rot,3)};
            eye.pos={number(pos,0),-number(pos,1),-number(pos,2)};
        }
        cal.valid=cal.displayW && cal.displayH && cal.display[0].fx>0 && cal.display[0].fy>0;
        auto imu=root.GetNamedObject(L"IMU").GetNamedObject(L"device_1").GetNamedArray(L"imu_noises");
        for (int i=0;i<4;++i) cal.imuNoises[i]=number(imu,i);
    } catch (const winrt::hresult_error&) { return {}; }
    return cal;
}
XMMATRIX XrealCalib::Projection(int eye, float n, float f) const {
    const Display& d = display[eye];
    // Пиксель u = fx·x/z + cx (OpenCV: y вниз, z вперёд) → границы пирамиды на расстоянии n.
    float l = -d.cx / d.fx * n, r = ((float)displayW - d.cx) / d.fx * n;
    float t = d.cy / d.fy * n, b = -((float)displayH - d.cy) / d.fy * n;
    return XMMatrixPerspectiveOffCenterRH(l, r, b, t, n, f);
}

float XrealCalib::HorizontalFovDeg(int eye) const {
    const Display& d = display[eye];
    return XMConvertToDegrees(std::atan(d.cx / d.fx) + std::atan(((float)displayW - d.cx) / d.fx));
}

float XrealCalib::VerticalFovRad(int eye) const {
    const Display& d = display[eye];
    return std::atan(d.cy / d.fy) + std::atan(((float)displayH - d.cy) / d.fy);
}
