#ifdef INFINITE_DESKTOP_XREAL
#include "id_xreal.h"
#include "xr/HeadTracker.h"
#include "xr/LookPan.h"
#include "xr/RollAngle.h"

namespace {
HeadTracker tracker;
XrealGlasses glasses;
LookPan view;
std::atomic<ULONGLONG> lastArrival{0};
std::atomic<unsigned> generation{0};
unsigned viewGeneration = 0;
bool paused = false;
RollReference rollReference;
float rollDegrees = 0;
constexpr ULONGLONG staleMs = 250;
// One 1920-wide desktop at the nominal horizontal angular extent of the glasses.
// Windows windows remain upright and are moved in physical pixels.
constexpr double pixelsPerRad = 1920.0 / (46.0 * 3.141592653589793 / 180.0);
}

void StartXreal(const wchar_t* biasPath) {
    tracker.SetBiasFile(biasPath);
    glasses.Start([previous = uint64_t{}, previousWall = ULONGLONG{}](const ImuSample& s) mutable {
        const auto now = GetTickCount64();
        if (!previous || s.tUs <= previous || s.tUs - previous > 250000 || now - previousWall > staleMs) {
            tracker.Reset();
            ++generation;
        }
        tracker.Push(s);
        previous = s.tUs;
        previousWall = now;
        lastArrival.store(now);
    });
}

void StopXreal() { glasses.Stop(); }
XrStatus XrealStatus() {
    if (paused) return XrStatus::Paused;
    const auto last = lastArrival.load();
    return last && GetTickCount64() - last < staleMs ? XrStatus::Tracking : XrStatus::Waiting;
}

void ToggleXreal() {
    paused = !paused;
    view.Reset();
}

void CenterXreal() {
    view.Reset();
    rollReference.Recenter();
    rollDegrees = 0;
}

float XrealRollDegrees() { return XrealStatus() == XrStatus::Tracking ? rollDegrees : 0; }

void XrealPan(bool suspend, int& dx, int& dy) {
    dx = dy = 0;
    const unsigned currentGeneration = generation.load();
    if (viewGeneration != currentGeneration) {
        viewGeneration = currentGeneration;
        view.Reset();
    }
    if (XrealStatus() != XrStatus::Tracking) {
        view.Reset();
        return;
    }
    const HeadPose pose = tracker.Pose(0.008f);
    if (!pose.valid) { rollDegrees = 0; return; }
    rollDegrees = rollReference.Sample(pose.orient);
    if (suspend) { view.Reset(); return; }
    XMFLOAT3 forward;
    XMStoreFloat3(&forward, XMVector3Rotate(XMVectorSet(0, 0, -1, 0), XMLoadFloat4(&pose.orient)));
    const double horizontal = std::hypot(forward.x, forward.z);
    if (horizontal < 0.05) { view.Reset(); return; }
    view.Step(std::atan2(forward.x, -forward.z), std::atan2(forward.y, horizontal),
              pixelsPerRad, dx, dy);
}
#endif
