#include "xr/RoomTracker.h"
#include "xr/XrealVio.h"
#include "xr/RoomFiles.h"
#include <winrt/base.h>

struct RoomShared {
    LONG stop;
    RoomSignal status;
    ULONGLONG updated;
    RoomPose pose;
};
namespace {
std::wstring Name(DWORD pid) {return L"Local\\InfiniteDesktopXreal.Room."+std::to_wstring(pid);}
}
bool RoomTracker::Start(const fs::path& exe) {
    Stop();
    auto name=Name(GetCurrentProcessId());
    memory=CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(RoomShared),name.c_str());
    if (!memory || GetLastError()==ERROR_ALREADY_EXISTS) {Stop();return false;}
    mutex=CreateMutexW(nullptr,FALSE,(name+L".lock").c_str());
    data=static_cast<RoomShared*>(MapViewOfFile(memory,FILE_MAP_ALL_ACCESS,0,0,sizeof(RoomShared)));
    if (!mutex || !data) {Stop();return false;}
    *data={};
    std::wstring cmd=L"\""+exe.wstring()+L"\" --xreal-room-tracker "+std::to_wstring(GetCurrentProcessId());
    STARTUPINFOW si{sizeof(si)}; PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(),cmd.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW|CREATE_SUSPENDED,
            nullptr,nullptr,&si,&pi)) {Stop();return false;}
    process=pi.hProcess;
    job=CreateJobObjectW(nullptr,nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION lim{};
    lim.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (job && SetInformationJobObject(job,JobObjectExtendedLimitInformation,&lim,sizeof(lim)))
        AssignProcessToJobObject(job,process);
    ResumeThread(pi.hThread); CloseHandle(pi.hThread);
    return true;
}
void RoomTracker::Stop() {
    if(data) InterlockedExchange(&data->stop,1);
    if(process && WaitForSingleObject(process,1200)==WAIT_TIMEOUT) {
        TerminateProcess(process,0); WaitForSingleObject(process,1000);
    }
    if(process) CloseHandle(process);
    if(job) CloseHandle(job);
    if(data) UnmapViewOfFile(data);
    if(mutex) CloseHandle(mutex);
    if(memory) CloseHandle(memory);
    process=memory=mutex=job=nullptr;data=nullptr;
}
RoomSignal RoomTracker::Read(RoomPose& out) {
    if (!data) return RoomSignal::Failed;
    DWORD lock=WaitForSingleObject(mutex,3);
    if(lock!=WAIT_OBJECT_0 && lock!=WAIT_ABANDONED) return RoomSignal::Lost;
    auto status=data->status;
    out=data->pose;
    if(status==RoomSignal::Tracking && GetTickCount64()-data->updated>350) status=RoomSignal::Lost;
    ReleaseMutex(mutex);
    if((status==RoomSignal::Starting || status==RoomSignal::Tracking || status==RoomSignal::Lost) &&
        WaitForSingleObject(process,0)==WAIT_OBJECT_0) return RoomSignal::Failed;
    return status;
}
int RoomTrackerChild(DWORD owner) {
    auto name=Name(owner);
    HANDLE parent=OpenProcess(SYNCHRONIZE,FALSE,owner);
    HANDLE mem=OpenFileMappingW(FILE_MAP_ALL_ACCESS,FALSE,name.c_str());
    HANDLE mx=OpenMutexW(SYNCHRONIZE|MUTEX_MODIFY_STATE,FALSE,(name+L".lock").c_str());
    if(!parent || !mem || !mx) return 2;
    auto state=static_cast<RoomShared*>(MapViewOfFile(mem,FILE_MAP_ALL_ACCESS,0,0,sizeof(RoomShared)));
    if(!state) return 2;
    auto publish=[&](RoomSignal s,const RoomPose& p={}) {
        auto ret=WaitForSingleObject(mx,100);
        if(ret==WAIT_OBJECT_0 || ret==WAIT_ABANDONED) {
            state->status=s;state->pose=p;state->updated=GetTickCount64(); ReleaseMutex(mx);
        }
    };
    try {
        winrt::init_apartment();
        if (!fs::exists(RoomRuntime()/L"basalt.dll")) {publish(RoomSignal::NoRuntime);return 1;}
        if (XrealCamUsb::FindWinUsbPath().empty()) {publish(RoomSignal::NoCamera);return 1;}
        XrealGlasses reader;
        auto cal=XrealCalib::Parse(reader.ReadCalibration());
        if (!cal.valid || cal.slamCount!=2) {publish(RoomSignal::NoCalibration);return 1;}
        wchar_t local[32768]{};
        if(!GetEnvironmentVariableW(L"LOCALAPPDATA",local,32768)) {publish(RoomSignal::Failed);return 1;}
        XrealVio vio;
        if(!vio.Start(cal,fs::path(local)/L"InfiniteDesktopXreal"/L"vio")) {publish(RoomSignal::Failed);return 1;}
        std::atomic<uint64_t> imuTime{};
        XrealGlasses imu;
        imu.Start([&](const ImuSample& s) {imuTime.store(s.tUs); vio.PushImu(s);});
        auto started=GetTickCount64();
        uint64_t previous=0;
        while(!InterlockedCompareExchange(&state->stop,0,0) && WaitForSingleObject(parent,8)==WAIT_TIMEOUT) {
            VioPose vp;
            if(!vio.Latest(vp) || previous==vp.tNs) {
                if(!previous && GetTickCount64()-started>6000) publish(RoomSignal::Lost);
                continue;
            }
            previous=vp.tNs;
            int64_t age=int64_t(imuTime.load())-int64_t(vp.tNs/1000);
            RoomPose pose;
            pose.timestamp=vp.tNs;
            pose.features[0]=vp.features[0];pose.features[1]=vp.features[1];
            if(age>350000 || age< -100000 || vp.features[0]<4 || vp.features[1]<4) {publish(RoomSignal::Lost,pose);continue;}
            auto rot=XMQuaternionNormalize(XMLoadFloat4(&vp.rot));
            auto eyeOffset=(XMLoadFloat3(&cal.display[0].pos)+XMLoadFloat3(&cal.display[1].pos))*0.5f;
            pose.position=RoomVector(XMLoadFloat3(&vp.pos)+XMVector3Rotate(eyeOffset,rot));
            auto eyeRot=XMQuaternionSlerp(XMLoadFloat4(&cal.display[0].rot),XMLoadFloat4(&cal.display[1].rot),0.5f);
            XMStoreFloat4(&pose.orientation,XMQuaternionNormalize(XMQuaternionMultiply(eyeRot,rot)));
            pose.fx=(cal.display[0].fx+cal.display[1].fx)/(2*cal.displayW);
            pose.fy=(cal.display[0].fy+cal.display[1].fy)/(2*cal.displayH);
            pose.cx=(cal.display[0].cx+cal.display[1].cx)/(2*cal.displayW);
            pose.cy=(cal.display[0].cy+cal.display[1].cy)/(2*cal.displayH);
            if(XMVector3IsNaN(XMLoadFloat3(&pose.position)) || XMVector4IsNaN(XMLoadFloat4(&pose.orientation)) ||
               XMVector3IsInfinite(XMLoadFloat3(&pose.position))) {publish(RoomSignal::Lost);continue;}
            publish(RoomSignal::Tracking,pose);
        }
        // Keep feeding inertial samples while the camera pipeline drains.
        vio.StopCameras();
        imu.Stop();
        vio.Stop();
        return 0;
    } catch(...) {publish(RoomSignal::Failed);return 1;}
}
