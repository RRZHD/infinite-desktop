#include "xr/HeadTracker.h"
#include "xr/LookPan.h"
#include "xr/RollAngle.h"
#include "xr/RoomTracker.h"
#include "../src/id_xreal.h"

int TestXreal() {
    int failures = 0;
    auto check = [&](bool ok, const char* name) {
        if (!ok) { ++failures; wprintf(L"  FAIL XREAL %hs\n", name); }
    };
    RoomPose eye{{},{0,0,0,1},1.2f,2.1f,0.5f,0.5f};
    XMFLOAT3 mark{0,0,-1.5f}, result{};
    auto first = RoomSight(eye,0.5f,0.5f);
    auto panel = RoomPanel(eye,mark,0.001f,0.001f,100,50);
    auto second = first;
    second.origin.x=0.25f;
    second.direction=RoomVector(XMVector3Normalize(XMLoadFloat3(&mark)-XMLoadFloat3(&second.origin)));
    check(RoomDistance(first,second,result) && std::abs(result.z+1.5f)<0.001f,"two-view wall anchor in metres");
    check(!RoomDistance(first,first,result),"reject unobservable depth");
    float u{},v{},depth{};
    check(RoomIntersect(panel,first,u,v,depth) && std::abs(u-100)<0.01f && std::abs(v-50)<0.01f,"room cursor ray");
    float last=0;
    for(float z : {0.5f,0.f,-0.5f}) {
        eye.position.z=z;
        auto proj=RoomProjection(panel,eye,1920,1080);
        auto p=XMVector3TransformCoord(XMVectorSet(100,50,0,1),XMLoadFloat4x4(&proj));
        check(std::abs(XMVectorGetX(p)-960)<0.01f && std::abs(XMVectorGetY(p)-540)<0.01f,"fixed anchor under translation along sight");
        float size=proj._11/proj._44;
        check(size>last,"approaching enlarges window"); last=size;
    }
    eye.position.x=0.2f;
    auto proj=RoomProjection(panel,eye,1920,1080);
    auto point=XMVector3TransformCoord(XMVectorSet(115,38,0,1),XMLoadFloat4x4(&proj));
    check(XMVectorGetX(point)<960 && RoomIntersect(panel,RoomSight(eye,XMVectorGetX(point)/1920,XMVectorGetY(point)/1080),u,v,depth)
        && std::abs(u-115)<0.01f && std::abs(v-38)<0.01f,"parallax and input inverse");
    for (float angle : {-35.f, 0.f, 35.f}) {
        XMFLOAT4 q;
        XMStoreFloat4(&q, XMQuaternionRotationRollPitchYaw(0, 0, XMConvertToRadians(angle)));
        check(std::abs(HorizonDegrees(q, 0) - angle) < 0.001f, "roll counteracts tilt in screen coordinates");
    }
    RollReference horizon;
    auto roll = [](float angle) {
        XMFLOAT4 q;
        XMStoreFloat4(&q, XMQuaternionRotationRollPitchYaw(0, 0, XMConvertToRadians(angle)));
        return q;
    };
    horizon.Sample(roll(12));
    horizon.Recenter();
    check(std::abs(horizon.Sample(roll(12))) < 0.001f, "reset makes tilted pose neutral");
    check(std::abs(horizon.Sample(roll(-5)) + 17.f) < 0.001f, "compensation relative to new neutral");
    horizon.Recenter();
    horizon.Sample(roll(179));
    check(std::abs(horizon.Sample(roll(-179)) - 2.f) < 0.001f, "recenter across roll seam");
    LookPan camera;
    int x, y;
    camera.Step(3.13, 0.1, 1000, x, y);
    check(x == 0 && y == 0, "first pose anchors");
    camera.Step(-3.13, 0.2, 1000, x, y);
    check(x == 23 && y == -100, "right and up across +/-pi");
    camera.Step(3.13, 0.1, 1000, x, y);
    check(x == -23 && y == 100, "returns to same place");
    camera.Reset();
    camera.Step(-1, -0.5, 1000, x, y);
    check(x == 0 && y == 0, "resume without jump");
    for (int i = 1; i <= 4; ++i) camera.Step(-1.0 + i * 0.00015, -0.5, 1000, x, y);
    camera.Step(-1, -0.5, 1000, x, y);
    check(x == -1, "preserves subpixel movement");

    HeadTracker tracker;
    ImuSample sample{0, {}, {0, 9.81f, 0}};
    auto push = [&](int count) {
        for (int i = 0; i < count; ++i) { sample.tUs += 1000; tracker.Push(sample); }
    };
    push(2500);
    check(tracker.Pose(0).valid && tracker.BiasCalibrated(), "stationary IMU calibration");
    sample.gyro.y = -1;
    push(500);
    auto pose = tracker.Pose(0);
    XMFLOAT3 look;
    XMStoreFloat3(&look, XMVector3Rotate(XMVectorSet(0,0,-1,0), XMLoadFloat4(&pose.orient)));
    check(std::abs(std::atan2(look.x, -look.z) - 0.5) < 0.01, "rightward yaw in sensor axes");
    tracker.Reset();
    check(!tracker.Pose(0).valid, "stale orientation cleared on reconnect");
    const uint8_t shortReport[4]{1,2};
    check(!XrealGlasses::ParseImu(shortReport, 4, sample), "truncated USB report");
    wprintf(L"XREAL geometry and fusion: %d failures\n", failures);
    return failures;
}

// Explicit hardware probe. It does not initialize the desktop or move user windows.
int ProbeGlasses() {
    XrealGlasses glasses;
    HeadTracker tracker;
    wprintf(L"MCU present: %d, display mode: %d\n", glasses.Present(), glasses.GetDisplayMode());
    glasses.Start([&](const ImuSample& s) { tracker.Push(s); });
    Sleep(3600);
    glasses.Stop();
    const auto count = glasses.Samples();
    auto pose = tracker.Pose(0);
    wprintf(L"IMU samples: %llu, valid pose: %d, bias calibrated: %d\n",
            static_cast<unsigned long long>(count), pose.valid, tracker.BiasCalibrated());
    if (!count || !pose.valid) return 1;
    StartXreal(L"");
    for (int i = 0; i < 50 && XrealStatus() != XrStatus::Tracking; ++i) Sleep(100);
    Sleep(150);
    bool active = XrealStatus() == XrStatus::Tracking;
    int x, y;
    XrealPan(false, x, y);
    bool anchored = !x && !y;
    ToggleXreal();
    XrealPan(false, x, y);
    bool paused = XrealStatus() == XrStatus::Paused && !x && !y;
    ToggleXreal();
    XrealPan(false, x, y);
    bool resumed = XrealStatus() == XrStatus::Tracking && !x && !y;
    StopXreal();
    wprintf(L"Live desktop input: %d, first frame anchored: %d, pause: %d, resume: %d\n",
            active, anchored, paused, resumed);
    return active && anchored && paused && resumed ? 0 : 1;
}

int ProbeRoomTracking() {
    wchar_t file[32768]{}; GetModuleFileNameW(nullptr,file,32768);
    RoomTracker tracker;
    if(!tracker.Start(fs::path(file).parent_path().parent_path()/L"InfiniteDesktopXreal.exe")) return 1;
    RoomPose pose;
    int good=0;
    RoomSignal previous=RoomSignal::Starting;
    uint64_t lastSample=0;
    for(int i=0;i<450;++i) {
        auto status=tracker.Read(pose);
        if(status!=previous) {wprintf(L"Room tracking state %d\n",int(status));previous=status;}
        if(status==RoomSignal::Tracking && pose.timestamp!=lastSample) {++good;lastSample=pose.timestamp;}
        if(good==10) {
            wprintf(L"Optical features: left %d, right %d; ten distinct poses\n",pose.features[0],pose.features[1]);
            wprintf(L"Live calibrated pose in metres: %.3f %.3f %.3f; fx %.3f fy %.3f\n",
                pose.position.x,pose.position.y,pose.position.z,pose.fx,pose.fy);return 0;
        }
        if(status!=RoomSignal::Tracking && status!=RoomSignal::Lost && status!=RoomSignal::Starting) break;
        Sleep(100);
    }
    wprintf(L"Last feature counts %d/%d, distinct valid poses %d\n",pose.features[0],pose.features[1],good);
    return 1;
}
