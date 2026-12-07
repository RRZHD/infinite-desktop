#ifdef INFINITE_DESKTOP_XREAL
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <d2d1_1.h>
#include <algorithm>
#include "id_xreal_pointer.h"
#include <dwmapi.h>
#include <winrt/base.h>
#include <cmath>
#include <memory>
#include <vector>
#include "id_xreal.h"
#include "id_xreal_room.h"
#include "id_xreal_periphery.h"

#pragma comment(lib, "windowsapp.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")

namespace {
using namespace winrt;


struct DisplayMatch {
    wchar_t source[CCHDEVICENAME]{};
    HMONITOR monitor = nullptr;
    RECT rect{};
};
BOOL CALLBACK MatchMonitor(HMONITOR monitor, HDC, LPRECT, LPARAM data) {
    auto& match = *reinterpret_cast<DisplayMatch*>(data);
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, &info) || _wcsicmp(info.szDevice, match.source)) return TRUE;
    match.monitor = monitor;
    match.rect = info.rcMonitor;
    return FALSE;
}
#ifdef INFINITE_DESKTOP_XREAL_TEST
bool testPrimaryMonitor{};
#endif
DisplayMatch GlassesDisplay() {
    DisplayMatch match;
#ifdef INFINITE_DESKTOP_XREAL_TEST
    if(testPrimaryMonitor) {
        match.monitor=MonitorFromPoint({0,0},MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO info{sizeof(info)};
        if(GetMonitorInfoW(match.monitor,&info)) match.rect=info.rcMonitor;
        return match;
    }
#endif
    UINT32 pathCount = 0, modeCount = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount)) return match;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(), &modeCount, modes.data(), nullptr))
        return match;
    for (UINT32 i = 0; i < pathCount; ++i) {
        const auto& path = paths[i];
        DISPLAYCONFIG_TARGET_DEVICE_NAME target{};
        target.header = { DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME, sizeof(target), path.targetInfo.adapterId, path.targetInfo.id };
        if (DisplayConfigGetDeviceInfo(&target.header) ||
            (!wcsstr(target.monitorDevicePath, L"MRG3136") && !wcsstr(target.monitorFriendlyDeviceName, L"Air 2 Ultra"))) continue;
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
        source.header = { DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof(source), path.sourceInfo.adapterId, path.sourceInfo.id };
        if (!DisplayConfigGetDeviceInfo(&source.header)) {
            wcscpy_s(match.source, source.viewGdiDeviceName);
            EnumDisplayMonitors(nullptr, nullptr, MatchMonitor, reinterpret_cast<LPARAM>(&match));
            if (match.monitor) break;
        }
    }
    return match;
}

#ifdef INFINITE_DESKTOP_XREAL_TEST
POINT probePoint{-1, -1};
COLORREF probeColor = CLR_INVALID;
void SampleTestPixel(ID2D1DeviceContext* ctx) {
    if (probePoint.x < 0) return;
    com_ptr<ID2D1Image> target;
    ctx->GetTarget(target.put());
    auto bitmap = target.as<ID2D1Bitmap1>();
    auto p = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
                                      bitmap->GetPixelFormat());
    com_ptr<ID2D1Bitmap1> pixel;
    check_hresult(ctx->CreateBitmap(D2D1::SizeU(1, 1), nullptr, 0, &p, pixel.put()));
    D2D1_RECT_U region = {UINT(probePoint.x), UINT(probePoint.y), UINT(probePoint.x+1), UINT(probePoint.y+1)};
    check_hresult(pixel->CopyFromBitmap(nullptr, bitmap.get(), &region));
    D2D1_MAPPED_RECT map{};
    check_hresult(pixel->Map(D2D1_MAP_OPTIONS_READ, &map));
    probeColor = RGB(map.bits[2], map.bits[1], map.bits[0]);
    pixel->Unmap();
}
#endif


struct RotatedDesktop {
    HWND window = nullptr;
    RECT rect{};
    bool visible = false;
    com_ptr<ID3D11Device> device;
    com_ptr<ID2D1DeviceContext> context;
    com_ptr<IDXGISwapChain1> swap;
    com_ptr<ID2D1Bitmap1> desktop;
    HMONITOR monitor = nullptr;
    com_ptr<IDXGIOutputDuplication> duplication;
    SIZE size{};
    XrealPointer pointer;
    RECT work{};
    RECT startMenu{};
    HWND startHost = nullptr, lastForeground = nullptr;
    ULONGLONG nextShellScan = 0;

    ~RotatedDesktop() {
        pointer.Close(window);
        ClearXrealPeriphery();
        if (window) ShowWindow(window, SW_HIDE);
        duplication = nullptr;
        if (window) DestroyWindow(window);
    }

    void Open(const DisplayMatch& match) {
        monitor = match.monitor;
        rect = match.rect;
        WNDCLASSW cls{};
        cls.lpfnWndProc = XrealPointer::WindowProc;
        cls.hInstance = GetModuleHandleW(nullptr);
        cls.lpszClassName = L"InfiniteDesktopXrealHorizon";
        RegisterClassW(&cls);
        window = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
            cls.lpszClassName, L"", WS_POPUP, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
            nullptr, nullptr, cls.hInstance, &pointer);
        check_bool(window != nullptr);
        check_bool(SetLayeredWindowAttributes(window, 0, 255, LWA_ALPHA));
        // Keep this projection out of the source desktop.
        check_bool(SetWindowDisplayAffinity(window, WDA_EXCLUDEFROMCAPTURE));
        com_ptr<IDXGIFactory2> factory;
        check_hresult(CreateDXGIFactory1(__uuidof(IDXGIFactory2), factory.put_void()));
        com_ptr<IDXGIAdapter1> adapter;
        com_ptr<IDXGIOutput1> screen;
        for (UINT ai = 0; !screen; ++ai) {
            adapter = nullptr;
            check_hresult(factory->EnumAdapters1(ai, adapter.put()));
            for (UINT oi = 0; ; ++oi) {
                com_ptr<IDXGIOutput> out;
                const HRESULT hr = adapter->EnumOutputs(oi, out.put());
                if (hr == DXGI_ERROR_NOT_FOUND) break;
                check_hresult(hr);
                DXGI_OUTPUT_DESC od{};
                check_hresult(out->GetDesc(&od));
                if (od.Monitor == monitor) { screen = out.as<IDXGIOutput1>(); break; }
            }
        }
        check_hresult(D3D11CreateDevice(adapter.get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            nullptr, 0, D3D11_SDK_VERSION, device.put(), nullptr, nullptr));
        auto dxgi = device.as<IDXGIDevice>();
        com_ptr<ID2D1Device> d2d;
        check_hresult(D2D1CreateDevice(dxgi.get(), nullptr, d2d.put()));
        check_hresult(d2d->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, context.put()));

        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = rect.right - rect.left;
        desc.Height = rect.bottom - rect.top;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.SwapEffect = DXGI_SWAP_EFFECT_SEQUENTIAL;
        check_hresult(factory->CreateSwapChainForHwnd(device.get(), window, &desc, nullptr, nullptr, swap.put()));
        com_ptr<IDXGISurface> surface;
        check_hresult(swap->GetBuffer(0, __uuidof(IDXGISurface), surface.put_void()));
        com_ptr<ID2D1Bitmap1> target;
        auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
            D2D1::PixelFormat(desc.Format, D2D1_ALPHA_MODE_IGNORE), 96, 96);
        check_hresult(context->CreateBitmapFromDxgiSurface(surface.get(), &props, target.put()));
        context->SetTarget(target.get());
        context->SetUnitMode(D2D1_UNIT_MODE_PIXELS);

        SetPropW(window, L"NonRudeHWND", reinterpret_cast<HANDLE>(1));
        size = { rect.right - rect.left, rect.bottom - rect.top };
        check_hresult(screen->DuplicateOutput(device.get(), duplication.put()));
    }

    // The taskbar and Start flyout stay native, so their display pixels and hit
    // targets coincide. Store shell rectangles in monitor-local physical pixels.
    void UpdateShellRegion() {
        MONITORINFO mi{sizeof(mi)};
        check_bool(GetMonitorInfoW(monitor, &mi));
        RECT area = mi.rcWork;
        OffsetRect(&area, -rect.left, -rect.top);
        HWND fg = GetForegroundWindow();
        const auto now = GetTickCount64();
        if (lastForeground != fg || (!startHost && now >= nextShellScan)) {
            lastForeground = fg;
            nextShellScan = now + 250;
            auto findShell = [](HWND h, LPARAM data) -> BOOL {
                if (!IsWindowVisible(h)) return TRUE;
                DWORD cloak = 0;
                wchar_t cls[128]{};
                GetClassNameW(h, cls, ARRAYSIZE(cls));
                bool known = !wcscmp(cls,L"DV2ControlHost") || !wcscmp(cls,L"OpenShell.CMenuContainer");
                if (!known && !wcsstr(cls,L"CoreWindow") && !wcsstr(cls,L"Xaml") &&
                    !wcsstr(cls,L"Start") && h != GetForegroundWindow()) return TRUE;
                DwmGetWindowAttribute(h,DWMWA_CLOAKED,&cloak,sizeof(cloak));
                if (cloak) return TRUE;
                if (!known) {
                    DWORD pid = 0;
                    GetWindowThreadProcessId(h,&pid);
                    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
                    if (!proc) return TRUE;
                    wchar_t path[1024]; DWORD n = ARRAYSIZE(path);
                    if (QueryFullProcessImageNameW(proc,0,path,&n)) {
                        auto name = wcsrchr(path,L'\\');
                        known = name && (!_wcsicmp(name+1,L"StartMenuExperienceHost.exe") || !_wcsicmp(name+1,L"SearchHost.exe") || !_wcsicmp(name+1,L"SearchApp.exe"));
                    }
                    CloseHandle(proc);
                }
                if (!known) return TRUE;
                *reinterpret_cast<HWND*>(data) = h;
                return FALSE;
            };
            // Modern Start/Search can be foreground without appearing in EnumWindows.
            auto data = reinterpret_cast<LPARAM>(&startHost);
            if (!fg || findShell(fg,data)) EnumWindows(findShell,data);
        }
        RECT menu{};
        if (startHost) {
            RECT bounds{}; DWORD cloaked = 0;
            DwmGetWindowAttribute(startHost, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
            if (!IsWindowVisible(startHost) || cloaked || !GetWindowRect(startHost, &bounds)) startHost = nullptr;
            else if (IntersectRect(&menu, &bounds, &rect)) OffsetRect(&menu, -rect.left, -rect.top);
        }
        if (EqualRect(&area, &work) && EqualRect(&menu, &startMenu)) return;
        HRGN r = CreateRectRgnIndirect(&area);
        if (!IsRectEmpty(&menu)) {
            HRGN hole = CreateRectRgnIndirect(&menu);
            CombineRgn(r, r, hole, RGN_DIFF);
            DeleteObject(hole);
        }
        if (!SetWindowRgn(window, r, TRUE)) { DeleteObject(r); throw hresult_error(E_FAIL); }
        work = area; startMenu = menu;
    }

    void CopyWorkspace(ID2D1Bitmap1* source) {
        auto copy = [&](LONG l, LONG t, LONG r, LONG b) {
            if (l >= r || t >= b) return;
            D2D1_RECT_U part{UINT(l),UINT(t),UINT(r),UINT(b)};
            D2D1_POINT_2U dest{UINT(l),UINT(t)};
            check_hresult(desktop->CopyFromBitmap(&dest, source, &part));
        };
        RECT hole{};
        if (!IntersectRect(&hole, &work, &startMenu)) {
            copy(work.left, work.top, work.right, work.bottom);
            return;
        }
        copy(work.left, work.top, work.right, hole.top);
        copy(work.left, hole.bottom, work.right, work.bottom);
        copy(work.left, hole.top, hole.left, hole.bottom);
        copy(hole.right, hole.top, work.right, hole.bottom);
    }

    bool Draw(float degrees) {
        UpdateShellRegion();
        pointer.Update(window, rect, work, degrees);
        DXGI_OUTDUPL_FRAME_INFO frame{};
        com_ptr<IDXGIResource> resource;
        const bool room = XrealRoomActive();
        HRESULT hr = room ? DXGI_ERROR_WAIT_TIMEOUT : duplication->AcquireNextFrame(0, &frame, resource.put());
        if (hr != DXGI_ERROR_WAIT_TIMEOUT) {
            check_hresult(hr);
            struct Release { IDXGIOutputDuplication* d; ~Release() { d->ReleaseFrame(); } } release{duplication.get()};
            auto surface = resource.as<IDXGISurface>();
            com_ptr<ID2D1Bitmap1> source;
            check_hresult(context->CreateBitmapFromDxgiSurface(surface.get(), nullptr, source.put()));
            // Own the pixels across timeouts and frame releases.
            if (!desktop) {
                auto p = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE, source->GetPixelFormat());
                check_hresult(context->CreateBitmap(source->GetPixelSize(), nullptr, 0, &p, desktop.put()));
            }
            CopyWorkspace(source.get());
        }
        if (!desktop && !room) return false;
        context->BeginDraw();
        context->Clear(D2D1::ColorF(D2D1::ColorF::Black));
        if (room) {
            context->SetTransform(D2D1::Matrix3x2F::Identity());
            PrepareRoomFrame(rect);
            DrawXrealPeriphery(context.get(),rect,work,0);
            RoomStatusOverlay(context.get());
        } else {
            auto center = D2D1::Point2F(size.cx * 0.5f, size.cy * 0.5f);
            context->SetTransform(D2D1::Matrix3x2F::Rotation(degrees, center));
            DrawXrealPeriphery(context.get(), rect, work, degrees);
            D2D1_RECT_F viewport{float(work.left), float(work.top), float(work.right), float(work.bottom)};
            context->DrawBitmap(desktop.get(), &viewport, 1, D2D1_INTERPOLATION_MODE_LINEAR, &viewport);
        }
        check_hresult(context->EndDraw());
#ifdef INFINITE_DESKTOP_XREAL_TEST
        SampleTestPixel(context.get());
#endif
        check_hresult(swap->Present(0, 0));
        if (!visible || GetWindow(window, GW_HWNDPREV)) {
            SetWindowPos(window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
            visible = true;
        }
        return true;
    }
};
std::unique_ptr<RotatedDesktop> output;
ULONGLONG retryAfter = 0, opening = 0;
}

void CloseXrealRoll() { output.reset(); retryAfter = 0; }

bool XrealDisplayActive() {return GlassesDisplay().monitor!=nullptr;}

bool DrawXrealRoll(float degrees) {
    const auto now = GetTickCount64();
    if (now < retryAfter) return false;
    try {
        if (!output) {
            auto display = GlassesDisplay();
            if (!display.monitor) { retryAfter = now + 2000; return false; }
            output = std::make_unique<RotatedDesktop>();
            output->Open(display);
            opening = now;
        }
        if (output->Draw(degrees)) return true;
        if (now - opening > 1500) throw winrt::hresult_error(E_ABORT);
    } catch (const winrt::hresult_error& e) {
#ifdef INFINITE_DESKTOP_XREAL_TEST
        fwprintf(stderr, L"Roll renderer failed: %08X %ls\n", unsigned(e.code().value), e.message().c_str());
#endif
        OutputDebugStringW(e.message().c_str());
        output.reset();
        retryAfter = now + 2000;
    }
    return false;
}
#ifdef INFINITE_DESKTOP_XREAL_TEST
static void ProbeKey(WORD vk) {
    INPUT key[2]{};
    key[0].type = key[1].type = INPUT_KEYBOARD;
    key[0].ki.wVk = key[1].ki.wVk = vk;
    key[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, key, sizeof(INPUT));
}

int ProbeStart() {
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    auto pump = [] {
        MSG m; while (PeekMessageW(&m,nullptr,0,0,PM_REMOVE)) DispatchMessageW(&m);
        DrawXrealRoll(10);
        Sleep(15);
    };
    for (int i=0; i<20; ++i) pump();
    if (!output) return 1;
    const bool alreadyOpen = output->startHost != nullptr;
    if (!alreadyOpen) {
        INPUT keys[4]{};
        const WORD vks[]{VK_CONTROL,VK_ESCAPE,VK_ESCAPE,VK_CONTROL};
        for (int i=0;i<4;++i) {
            keys[i].type=INPUT_KEYBOARD; keys[i].ki.wVk=vks[i];
            if (i>=2) keys[i].ki.dwFlags=KEYEVENTF_KEYUP;
        }
        SendInput(4,keys,sizeof(INPUT));
    }
    for (int i=0; i<80; ++i) pump();
    bool ok = false;
    if (output) {
        auto& menu = output->startMenu;
        HRGN r = CreateRectRgn(0,0,0,0);
        const bool gotRegion = GetWindowRgn(output->window,r) != ERROR;
        const int center = (menu.left+menu.right)/2;
        const bool nativeMenu = gotRegion && !IsRectEmpty(&menu) &&
                                !PtInRegion(r,center,(menu.top+menu.bottom)/2);
        const bool taskbar = output->work.bottom < output->size.cy &&
                             !PtInRegion(r,output->size.cx/2,output->size.cy-2);
        wprintf(L"Start bounds %ld,%ld..%ld,%ld; workspace bottom %ld / %ld; native menu %d; bottom taskbar %d\n",
            menu.left,menu.top,menu.right,menu.bottom,output->work.bottom,output->size.cy,nativeMenu,taskbar);
        ok = nativeMenu && taskbar;
        DeleteObject(r);
        if (!alreadyOpen && output->startHost && GetForegroundWindow()==output->startHost) ProbeKey(VK_ESCAPE);
    }
    CloseXrealRoll();
    winrt::uninit_apartment();
    return ok ? 0 : 1;
}

void UsePrimaryRoomTestMonitor() {testPrimaryMonitor=true;}
bool GetXrealTestDisplay(RECT& monitor, RECT& work) {
    auto display = GlassesDisplay();
    MONITORINFO info{sizeof(info)};
    if (!display.monitor || !GetMonitorInfoW(display.monitor, &info)) return false;
    monitor = info.rcMonitor;
    work = info.rcWork;
    return true;
}

int SampleProjectedWindow(POINT source, COLORREF expected, float angle) {
    auto display=GlassesDisplay();
    float w=float(display.rect.right-display.rect.left), h=float(display.rect.bottom-display.rect.top);
    auto screen=D2D1::Matrix3x2F::Rotation(angle,{w/2,h/2}).TransformPoint(
        {float(source.x-display.rect.left),float(source.y-display.rect.top)});
    probePoint={LONG(std::lround(screen.x)),LONG(std::lround(screen.y))};
    bool ok=false;
    for (int i=0;i<120 && !ok;++i) {
        MSG m; while (PeekMessageW(&m,nullptr,0,0,PM_REMOVE)) DispatchMessageW(&m);
        ok=DrawXrealRoll(angle) && abs(GetRValue(probeColor)-GetRValue(expected))<10 &&
            abs(GetGValue(probeColor)-GetGValue(expected))<10 && abs(GetBValue(probeColor)-GetBValue(expected))<10;
        Sleep(12);
    }
    wprintf(L"Adjacent window at %ld,%ld projected to %ld,%ld; pixel %06x expected %06x: %ls\n",
        source.x,source.y,probePoint.x,probePoint.y,probeColor,expected,ok?L"OK":L"FAIL");
    probePoint={-1,-1};
    return ok?0:1;
}

// Sample a known marker after the same GPU transform used in the glasses. Change
// its color under the visible overlay to also detect frozen/recursive capture.
int ProbeHorizon() {
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    auto display = GlassesDisplay();
    if (!display.monitor) { wprintf(L"No active Air 2 Ultra display\n"); return 1; }
    int w = display.rect.right - display.rect.left, h = display.rect.bottom - display.rect.top;
    int x = w / 2 + w / 5, y = h / 2;
    WNDCLASSW cls{};
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpfnWndProc = DefWindowProcW;
    cls.lpszClassName = L"XrealRollMarker";
    RegisterClassW(&cls);
    HWND marker = CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_TOPMOST|WS_EX_NOACTIVATE,
        cls.lpszClassName, L"", WS_POPUP, display.rect.left+x-12, display.rect.top+y-12,
        25, 25, nullptr, nullptr, cls.hInstance, nullptr);
    if (!marker) return 1;
    ShowWindow(marker, SW_SHOWNOACTIVATE);
    bool ok = true;
    HWND originalLayer = nullptr;
    for (float angle : {12.f, 0.f, -12.f}) {
        COLORREF expected = angle > 0 ? RGB(14,206,75) : RGB(215,51,127);
        HBRUSH b = CreateSolidBrush(expected);
        HDC dc = GetDC(marker); RECT r{0,0,25,25};
        FillRect(dc, &r, b); ReleaseDC(marker,dc); DeleteObject(b); GdiFlush();
        auto pt = D2D1::Matrix3x2F::Rotation(angle, D2D1::Point2F(w/2.f,h/2.f)).TransformPoint(
            D2D1::Point2F(float(x),float(y)));
        probePoint = {LONG(std::lround(pt.x)),LONG(std::lround(pt.y))};
        bool found = false;
        for (int i=0; i<100 && !found; ++i) {
            MSG msg; while (PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) DispatchMessageW(&msg);
            if (DrawXrealRoll(angle) && abs(GetRValue(expected)-GetRValue(probeColor)) < 12 &&
                abs(GetGValue(expected)-GetGValue(probeColor)) < 12 &&
                abs(GetBValue(expected)-GetBValue(probeColor)) < 12) found = true;
            Sleep(15);
        }
        wprintf(L"Roll %+.0f deg: marker %06x, expected %06x, %ls\n", angle, probeColor, expected, found?L"OK":L"FAIL");
        POINT sourcePoint{display.rect.left+x, display.rect.top+y};
        const bool passesInput = GetAncestor(WindowFromPoint(sourcePoint), GA_ROOT) == marker;
        wprintf(L"Underlying window receives hit testing: %d\n", passesInput);
        if (output && !originalLayer) originalLayer = output->window;
        const bool sameLayer = output && output->window == originalLayer;
        ok &= found && passesInput && sameLayer;
    }
    probePoint = {-1,-1};
    CloseXrealRoll();
    DestroyWindow(marker);
    UnregisterClassW(cls.lpszClassName, cls.hInstance);
    winrt::uninit_apartment();
    return ok ? 0 : 1;
}
#endif
#endif
