#ifdef INFINITE_DESKTOP_XREAL
#include "xr/RoomTracker.h"
#include "id_common.h"
#include "id_xreal.h"
#include "id_xreal_room.h"
#include <unordered_map>

namespace {
RoomTracker tracking;
#ifdef INFINITE_DESKTOP_XREAL_TEST
bool testRoom{};
#endif
bool active{}, haveOrigin{}, aiming{};
RoomSignal signal{};
RoomPose pose{}, reference{}, firstPose{};
RECT monitor{};
double canvasX{},canvasY{};
RoomRay firstRay{};
HWND chosen{}, selected{};
DWORD selectedPid{};
DWORD chosenPid{};
std::wstring message;
ULONGLONG until{};
struct Placement { DWORD pid{}; RoomSheet sheet{}; RECT world{}; };
std::unordered_map<HWND,Placement> pinned;
struct Drawn { HWND h{}; RoomSheet sheet{}; RECT world{}; };
std::vector<Drawn> frame;
std::vector<Drawn> visible;

bool Russian() { return !wcscmp(Tr(S_LOCALE),L"ru-ru"); }
const wchar_t* T(const wchar_t* ru,const wchar_t* en) {return Russian()?ru:en;}
void Hint(const wchar_t* text) {message=text;until=GetTickCount64()+4000;}
float Width() {return float(monitor.right-monitor.left);}
float Height() {return float(monitor.bottom-monitor.top);}
XMFLOAT3 AtDepth(const RoomPose& p,float depth) {
    return RoomVector(XMLoadFloat3(&p.position)+XMVector3Rotate(XMVectorSet(0,0,-depth,0),XMLoadFloat4(&p.orientation)));
}
void Shift(RoomSheet& sheet,float u,float v) {
    sheet.origin=RoomVector(XMLoadFloat3(&sheet.origin)+u*XMLoadFloat3(&sheet.right)+v*XMLoadFloat3(&sheet.down));
}
}

#ifdef INFINITE_DESKTOP_XREAL_TEST
void RoomTestPose(const RoomPose& input) {active=testRoom=true;pose=input;}
#endif
bool XrealRoomActive() {return active;}
void EndXrealRoom() {
    if(!active) return;
#ifdef INFINITE_DESKTOP_XREAL_TEST
    testRoom=false;
#endif
    tracking.Stop();
    active=haveOrigin=aiming=false;
    chosen=selected=nullptr;
    pinned.clear(); frame.clear(); visible.clear(); message.clear(); until=0;
}
void ToggleXrealRoom() {
    if(active) {
        EndXrealRoom();
        CenterXreal();
        StartXreal(ConfigPath(L"gyro-bias.txt").c_str());
        return;
    }
    if(!XrealDisplayActive()) {
        NOTIFYICONDATAW notice{sizeof(notice)};
        notice.hWnd=g_app->hud; notice.uID=1; notice.uFlags=NIF_INFO; notice.dwInfoFlags=NIIF_INFO;
        wcscpy_s(notice.szInfoTitle,L"Infinite Desktop · XREAL");
        wcscpy_s(notice.szInfo,T(L"Включите дисплей Air 2 Ultra в параметрах экрана Windows и повторите сочетание.",
                                 L"Enable the Air 2 Ultra display in Windows Display settings and press the shortcut again."));
        Shell_NotifyIconW(NIM_MODIFY,&notice);
        return;
    }
    wchar_t exe[32768]{};
    GetModuleFileNameW(nullptr,exe,32768);
    StopXreal();
    active=true;
    signal=tracking.Start(exe)?RoomSignal::Starting:RoomSignal::Failed;
    canvasX=g_app->camX; canvasY=g_app->camY;
}
void PrepareRoomFrame(RECT bounds) {
    monitor=bounds;
#ifdef INFINITE_DESKTOP_XREAL_TEST
    if(testRoom) signal=RoomSignal::Tracking;
    else
#endif
    signal=tracking.Read(pose);
    if(signal==RoomSignal::Tracking && !haveOrigin) {reference=pose;haveOrigin=true;}
    frame.clear(); visible.clear();
    std::erase_if(pinned,[](const auto& entry) {
        DWORD pid{}; GetWindowThreadProcessId(entry.first,&pid);
        return pid!=entry.second.pid;
    });
}
bool RoomWindowTransform(HWND h,const RECT& world,D2D1_MATRIX_4X4_F& matrix) {
    if(signal!=RoomSignal::Tracking || !haveOrigin) return false;
    RoomSheet sheet;
    auto it=pinned.find(h);
    if(it!=pinned.end()) {
        auto& a=it->second;
        sheet=a.sheet;
        Shift(sheet,float(world.left-a.world.left),float(world.top-a.world.top));
    } else {
        constexpr float depth=1.5f;
        sheet=RoomPanel(reference,AtDepth(reference,depth),depth/(reference.fx*Width()),depth/(reference.fy*Height()),
            float(reference.cx*Width()+monitor.left+canvasX-world.left),float(reference.cy*Height()+monitor.top+canvasY-world.top));
    }
    auto m=RoomProjection(sheet,pose,Width(),Height());
    // Test the four homogeneous corners; a window straddling a viewport edge stays visible.
    float x[4]{},y[4]{},z[4]{};
    for(int i=0;i<4;++i) {
        float u=(i&1)?float(world.right-world.left):0, v=(i&2)?float(world.bottom-world.top):0;
        x[i]=u*m._11+v*m._21+m._41; y[i]=u*m._12+v*m._22+m._42; z[i]=u*m._14+v*m._24+m._44;
    }
    auto all=[&](auto outside){for(int i=0;i<4;++i) if(!outside(i)) return false; return true;};
    if(all([&](int i){return z[i]<=0.04f;}) || all([&](int i){return x[i]<0;}) ||
       all([&](int i){return y[i]<0;}) || all([&](int i){return x[i]>Width()*z[i];}) ||
       all([&](int i){return y[i]>Height()*z[i];})) return false;
    static_assert(sizeof(matrix)==sizeof(m));
    memcpy(&matrix,&m,sizeof(m));
    frame.push_back({h,sheet,world});
    return true;
}
void RoomWindowDrawn(HWND h) {
    auto entry=std::find_if(frame.begin(),frame.end(),[&](const auto& w){return w.h==h;});
    if(entry!=frame.end()) visible.push_back(*entry);
}
HWND RoomPointerAt(POINT display,HWND held,POINT& native) {
    if(!active || signal!=RoomSignal::Tracking || Width()<=0 || Height()<=0) return nullptr;
    auto ray=RoomSight(pose,(display.x-monitor.left)/Width(),(display.y-monitor.top)/Height());
    for(auto it=visible.rbegin();it!=visible.rend();++it) {
        if(held && held!=it->h) continue;
        float u,v,dist;
        if(!RoomIntersect(it->sheet,ray,u,v,dist)) continue;
        if(!held && (u<0 || v<0 || u>=it->world.right-it->world.left || v>=it->world.bottom-it->world.top)) continue;
        RECT r{};
        if(!GetWindowRect(it->h,&r)) continue;
        native={r.left+LONG(std::floor(u)),r.top+LONG(std::floor(v))};
        return it->h;
    }
    return nullptr;
}
void SelectRoomWindow(HWND window) {
    selected=window;
    GetWindowThreadProcessId(window,&selectedPid);
}
void AimXrealRoom() {
    if(!active || signal!=RoomSignal::Tracking || !haveOrigin) return;
    auto ray=RoomSight(pose,0.5f,0.5f);
    if(!aiming) {
        chosen=GetForegroundWindow();
        DWORD pid{}; GetWindowThreadProcessId(selected,&pid);
        if(!IsTracked(*g_app,chosen) && selected && selectedPid==pid && IsTracked(*g_app,selected)) chosen=selected;
        if(!IsTracked(*g_app,chosen)) {
            POINT ignored{}, center{(monitor.left+monitor.right)/2,(monitor.top+monitor.bottom)/2};
            chosen=RoomPointerAt(center,nullptr,ignored);
        }
        if(!chosen) {Hint(T(L"Сначала выберите окно мышью",L"Select a window first"));return;}
        GetWindowThreadProcessId(chosen,&chosenPid);
        firstPose=pose;firstRay=ray;aiming=true;return;
    }
    DWORD pid{};GetWindowThreadProcessId(chosen,&pid);
    if(pid!=chosenPid || !IsTracked(*g_app,chosen)) {aiming=false;return;}
    XMFLOAT3 point;
    if(!RoomDistance(firstRay,ray,point)) {
        Hint(T(L"Шагните в сторону и снова наведитесь на ту же точку",L"Step sideways and aim at the same point again"));return;
    }
    for(const auto& win:g_app->wins) if(win.hwnd==chosen) {
        auto r=win.world;
        // Preserve the physical size that this window had on the initial desktop.
        auto panel=RoomPanel(firstPose,point,1.5f/(reference.fx*Width()),1.5f/(reference.fy*Height()),
            (r.right-r.left)*0.5f,(r.bottom-r.top)*0.5f);
        pinned[chosen]={pid,panel,r};
        break;
    }
    aiming=false;Hint(T(L"Окно закреплено",L"Window anchored"));
}
void RoomStatusOverlay(ID2D1DeviceContext* ctx) {
    const wchar_t* text=nullptr;
    switch(signal) {
    case RoomSignal::Starting: text=T(L"Запуск камер и позиционного трекинга…",L"Starting cameras and position tracking…");break;
    case RoomSignal::Lost: text=T(L"Нет надёжной позы. Посмотрите на освещённые предметы.",L"Tracking lost. Look at well-lit features.");break;
    case RoomSignal::NoCamera: text=T(L"Камерам XREAL нужен WinUSB на интерфейсе MI_03",L"XREAL cameras require WinUSB on interface MI_03");break;
    case RoomSignal::NoRuntime: text=T(L"Рядом с программой нужна папка xreal-room",L"The xreal-room folder must be beside the executable");break;
    case RoomSignal::NoCalibration: text=T(L"Не удалось прочитать заводскую калибровку очков",L"Could not read the glasses calibration");break;
    case RoomSignal::Failed: text=T(L"Не удалось запустить трекер комнаты",L"Room tracker could not start");break;
    default: if(GetTickCount64()<until) text=message.c_str();
        else if(aiming) text=T(L"Шагните в сторону. Та же точка → повторите сочетание привязки",L"Step sideways. Aim at the same point and press the anchor shortcut again.");
    }
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush;
    if(FAILED(ctx->CreateSolidColorBrush(D2D1::ColorF(1,1,1),&brush))) return;
    if(signal==RoomSignal::Tracking) {
        float x=Width()/2,y=Height()/2;
        ctx->DrawLine({x-5,y},{x+5,y},brush.Get()); ctx->DrawLine({x,y-5},{x,y+5},brush.Get());
    }
    if(!text) return;
    static Microsoft::WRL::ComPtr<IDWriteTextFormat> font;
    if(!font) {
        Microsoft::WRL::ComPtr<IDWriteFactory> factory;
        if(FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,__uuidof(IDWriteFactory),
                reinterpret_cast<IUnknown**>(factory.GetAddressOf())))) return;
        if(FAILED(factory->CreateTextFormat(L"Segoe UI",nullptr,DWRITE_FONT_WEIGHT_NORMAL,DWRITE_FONT_STYLE_NORMAL,
                DWRITE_FONT_STRETCH_NORMAL,20,L"",&font))) return;
        font->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    ctx->DrawText(text,UINT32(wcslen(text)),font.Get(),{12,Height()*0.72f,Width()-12,Height()*0.98f},brush.Get());
}
#endif
