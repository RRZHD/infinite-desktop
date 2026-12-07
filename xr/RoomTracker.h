#pragma once
#include "xr/RoomGeometry.h"
enum class RoomSignal { Starting, Tracking, NoCamera, NoRuntime, NoCalibration, Failed, Lost };
int RoomTrackerChild(DWORD parent);
class RoomTracker {
public:
    bool Start(const std::filesystem::path& program);
    void Stop();
    ~RoomTracker() { Stop(); }
    RoomSignal Read(RoomPose& out);
private:
    HANDLE process{}, memory{}, mutex{}, job{};
    struct RoomShared* data{};
};
