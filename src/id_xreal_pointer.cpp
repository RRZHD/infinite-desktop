#ifdef INFINITE_DESKTOP_XREAL
#include "id_common.h"
#include "id_xreal_pointer.h"
#include "id_xreal_room.h"
#include <windowsx.h>

namespace {
std::atomic<HWND> activeLayer{};
constexpr WORD buttons = MK_LBUTTON | MK_RBUTTON | MK_MBUTTON | MK_XBUTTON1 | MK_XBUTTON2;

TrackedWin* Tracked(HWND root) {
    for (auto& w : g_app->wins) if (w.hwnd == root) return &w;
    return nullptr;
}

POINT World(POINT source) {
    return {source.x + LONG(std::lround(g_app->camX)), source.y + LONG(std::lround(g_app->camY))};
}

bool Down(UINT m) {
    return m == WM_LBUTTONDOWN || m == WM_RBUTTONDOWN || m == WM_MBUTTONDOWN || m == WM_XBUTTONDOWN;
}
bool Up(UINT m) {
    return m == WM_LBUTTONUP || m == WM_RBUTTONUP || m == WM_MBUTTONUP || m == WM_XBUTTONUP;
}
bool SizeHandle(int part) { return part >= HTLEFT && part <= HTBOTTOMRIGHT; }

UINT NonClient(UINT msg) {
    if (msg >= WM_MOUSEMOVE && msg <= WM_MBUTTONDBLCLK) return WM_NCMOUSEMOVE + msg - WM_MOUSEMOVE;
    if (msg >= WM_XBUTTONDOWN && msg <= WM_XBUTTONDBLCLK) return WM_NCXBUTTONDOWN + msg - WM_XBUTTONDOWN;
    return msg;
}
}

HWND XrealPointerLayer(POINT point) {
    HWND h = activeLayer.load();
    return h && WindowFromPoint(point) == h ? h : nullptr;
}

WORD XrealMouseKeys() {
    WORD keys = 0;
    for (auto [vk, flag] : {std::pair{VK_LBUTTON,MK_LBUTTON}, {VK_RBUTTON,MK_RBUTTON},
            {VK_MBUTTON,MK_MBUTTON}, {VK_XBUTTON1,MK_XBUTTON1}, {VK_XBUTTON2,MK_XBUTTON2},
            {VK_CONTROL,MK_CONTROL}, {VK_SHIFT,MK_SHIFT}})
        if (GetAsyncKeyState(vk) < 0) keys |= flag;
    return keys;
}

POINT XrealPointer::Source(POINT physical) const {
    if (XrealRoomActive() && pressed.root) {
        POINT native{};
        RECT rect{};
        if (RoomPointerAt(physical,pressed.root,native) && GetWindowRect(pressed.root,&rect)) {
            if(auto w=Tracked(pressed.root))
                return {native.x-rect.left+w->world.left-LONG(std::lround(g_app->camX)),
                        native.y-rect.top+w->world.top-LONG(std::lround(g_app->camY))};
        }
    }
    // Match the exact pixel center used for the monitor-local render transform.
    auto p = D2D1::Matrix3x2F::ReinterpretBaseType(&inverse)->TransformPoint({
        float(physical.x - monitor.left), float(physical.y - monitor.top)});
    return {monitor.left + LONG(std::lround(p.x)), monitor.top + LONG(std::lround(p.y))};
}

POINT XrealPointer::Native(HWND root, POINT source) const {
    // A window beyond the viewport can be parked somewhere else by Windows.
    // Preserve its world-local pixel when addressing its native client or frame.
    if (!g_app->overview) {
        auto w = Tracked(root);
        RECT r{};
        if (w && (w->parkedOff || !PtInRect(&work, source)) && GetWindowRect(root, &r)) {
            POINT p = World(source);
            return {r.left + p.x - w->world.left, r.top + p.y - w->world.top};
        }
    }
    return source;
}

XrealPointer::Hit XrealPointer::Target(HWND layer, POINT source, HWND only) const {
    const bool native = PtInRect(&work, source);
    if (!only && !native && g_app->overview && g_app->ov) return {g_app->ov,g_app->ov,HTCLIENT,source};
    for (HWND h = GetTopWindow(nullptr); h; h = GetWindow(h, GW_HWNDNEXT)) {
        if (only && h!=only) continue;
        if (h == layer || !IsWindowVisible(h) || IsIconic(h) || !IsWindowEnabled(h)) continue;
        RECT r{};
        POINT test = source;
        if (only || native) {
            if (!GetWindowRect(h,&r) || !PtInRect(&r,test)) continue;
        } else {
            auto w = Tracked(h);
            if (!w) continue;
            r = VisWorld(*w);
            if (!PtInRect(&r, World(source))) continue;
            test = Native(h,source);
        }
        DWORD cloak = 0;
        if (SUCCEEDED(DwmGetWindowAttribute(h,DWMWA_CLOAKED,&cloak,sizeof(cloak))) && cloak) continue;
        if (GetWindowLongPtrW(h,GWL_EXSTYLE) & WS_EX_TRANSPARENT) continue;
        DWORD_PTR part{};
        if (!SendMessageTimeoutW(h,WM_NCHITTEST,0,MAKELPARAM(test.x,test.y),
                SMTO_ABORTIFHUNG | SMTO_BLOCK,20,&part) || int(part) <= HTNOWHERE) continue;
        HWND child = h;
        if (int(part) == HTCLIENT) for (;;) {
            POINT local = test;
            ScreenToClient(child,&local);
            HWND next = ChildWindowFromPointEx(child,local,CWP_SKIPDISABLED|CWP_SKIPINVISIBLE|CWP_SKIPTRANSPARENT);
            if (!next || next == child) break;
            child = next;
        }
        return {h,child,int(part),test};
    }
    return {};
}

POINT XrealPointer::CapturedSource(HWND receiver, POINT physical) {
    HWND h = activeLayer.load();
    if (!h || GetCapture() != receiver) return physical;
    auto self = reinterpret_cast<XrealPointer*>(GetWindowLongPtrW(h,GWLP_USERDATA));
    return self && !self->sendingLocal && self->pressed.window == receiver ? self->Source(physical) : physical;
}

LPARAM XrealPointer::CapturedClient(HWND receiver, UINT msg, LPARAM lp) {
    if ((msg != WM_MOUSEMOVE && !Up(msg)) || GetCapture() != receiver) return lp;
    POINT at{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
    ClientToScreen(receiver,&at);
    at = CapturedSource(receiver,at);
    ScreenToClient(receiver,&at);
    return MAKELPARAM(at.x,at.y);
}

void XrealPointer::MoveFrame(POINT source) {
    auto w = Tracked(pressed.root);
    if (!w) return;
    POINT p = World(source);
    LONG dx = p.x-gripAnchor.x, dy = p.y-gripAnchor.y;
    RECT r = gripRect;
    int side = pressed.part;
    if (side == HTCAPTION) OffsetRect(&r,dx,dy);
    else {
        const LONG minW = GetSystemMetrics(SM_CXMINTRACK), minH = GetSystemMetrics(SM_CYMINTRACK);
        if (side==HTLEFT || side==HTTOPLEFT || side==HTBOTTOMLEFT) r.left = min(r.left+dx,r.right-minW);
        if (side==HTRIGHT || side==HTTOPRIGHT || side==HTBOTTOMRIGHT) r.right = max(r.right+dx,r.left+minW);
        if (side==HTTOP || side==HTTOPLEFT || side==HTTOPRIGHT) r.top = min(r.top+dy,r.bottom-minH);
        if (side==HTBOTTOM || side==HTBOTTOMLEFT || side==HTBOTTOMRIGHT) r.bottom = max(r.bottom+dy,r.top+minH);
    }
    if (EqualRect(&r,&w->world)) return;
    w->world = r;
    if (side != HTCAPTION)
        SetWindowPos(w->hwnd,nullptr,0,0,r.right-r.left,r.bottom-r.top,SWP_NOMOVE|SWP_NOACTIVATE|SWP_NOZORDER);
    RepositionAll(*g_app);
}

void XrealPointer::Finish(HWND layer) {
    if (g_app) {
        if (canvasDrag) g_app->dragging.store(false);
        if (draggingFrame) g_app->xrHeldWindow = nullptr;
        g_app->xrProjectedMove = false;
    }
    pressed = {};
    canvasDrag = draggingFrame = false;
    if (layer && GetCapture() == layer) ReleaseCapture();
}

void XrealPointer::Update(HWND layer, RECT display, RECT workspace, float angle) {
    monitor = display;
    work = workspace;
    OffsetRect(&work,display.left,display.top);
    inverse = D2D1::Matrix3x2F::Rotation(-angle,{(display.right-display.left)*0.5f,(display.bottom-display.top)*0.5f});
    // Finish any ongoing gesture through the same input surface, including at zero roll.
    bool enabled = g_app && (XrealRoomActive() || std::abs(angle) >= 0.001f || pressed.window || canvasDrag);
    if (enabled != (activeLayer.load() == layer)) {
        auto ex = GetWindowLongPtrW(layer,GWL_EXSTYLE);
        SetWindowLongPtrW(layer,GWL_EXSTYLE, enabled ? ex & ~WS_EX_TRANSPARENT : ex | WS_EX_TRANSPARENT);
        activeLayer.store(enabled ? layer : nullptr);
    }
    // A native control may take capture and receive the release itself.
    if ((pressed.window || canvasDrag) && !(XrealMouseKeys() & buttons) &&
            GetCapture() != layer) Finish(layer);
    if (draggingFrame) {
        POINT p{};
        if (GetCursorPos(&p)) MoveFrame(Source(p));
    }
}

void XrealPointer::Close(HWND layer) {
    activeLayer.store(nullptr);
    Finish(layer);
}

void XrealPointer::Dispatch(HWND layer, UINT msg, WPARAM wp, POINT physical) {
    POINT source = Source(physical);
    const bool wheel = msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL;
    if (pressed.window && !IsWindow(pressed.window)) Finish(layer);
    Hit hit;
    const bool room=XrealRoomActive();
    if(room) {
        POINT native{};
        auto root=RoomPointerAt(physical,pressed.window && !wheel ? pressed.root : nullptr,native);
        if(!root) {if(Up(msg)) Finish(layer);return;}
        hit=pressed.window && !wheel ? pressed : Target(layer,native,root);
        hit.screen=native;
        if(!pressed.root) {
            RECT rect{};
            if(auto w=Tracked(root); w && GetWindowRect(root,&rect))
                source={native.x-rect.left+w->world.left-LONG(std::lround(g_app->camX)),
                        native.y-rect.top+w->world.top-LONG(std::lround(g_app->camY))};
        }
    } else {
        hit=pressed.window && !wheel ? pressed : Target(layer,source);
        if (pressed.window && !wheel) hit.screen = Native(hit.root,source);
    }
    if (!room && HandleCanvasMouse(*g_app,msg,source,hit.window ? hit.window : GetShellWindow(),DWORD(wp),
                                   (wp & MK_CONTROL) != 0, (GetAsyncKeyState(VK_MENU) & 0x8000) != 0)) {
        if (msg == WM_MBUTTONDOWN) { canvasDrag = true; SetCapture(layer); }
        if (msg == WM_MBUTTONUP && canvasDrag) Finish(layer);
        return;
    }
    if (msg == WM_MOUSEMOVE && g_app->dragging.load()) return;
    if (msg == WM_MOUSEMOVE) {
        HCURSOR shape = nullptr;
        switch (hit.part) {
            case HTTOP: case HTBOTTOM: shape = LoadCursorW(nullptr,IDC_SIZENS); break;
            case HTLEFT: case HTRIGHT: shape = LoadCursorW(nullptr,IDC_SIZEWE); break;
            case HTTOPLEFT: case HTBOTTOMRIGHT: shape = LoadCursorW(nullptr,IDC_SIZENWSE); break;
            case HTTOPRIGHT: case HTBOTTOMLEFT: shape = LoadCursorW(nullptr,IDC_SIZENESW); break;
            case HTCLIENT:
                if (hit.window) shape = reinterpret_cast<HCURSOR>(GetClassLongPtrW(hit.window,GCLP_HCURSOR));
                break;
        }
        cursor = shape ? shape : LoadCursorW(nullptr,IDC_ARROW);
        SetCursor(cursor);
    }
    if (msg == WM_MOUSEMOVE && hover != hit.window) {
        if (hover && IsWindow(hover)) PostMessageW(hover,WM_MOUSELEAVE,0,0);
        hover = hit.window;
    }
    if (!hit.window) return;
    if (Down(msg)) {
        if(room) SelectRoomWindow(hit.root);
        if (lastClick == hit.window && lastButton == msg && lastPart == hit.part && GetMessageTime()-lastTime <= GetDoubleClickTime() &&
            abs(physical.x-lastPosition.x) <= GetSystemMetrics(SM_CXDOUBLECLK)/2 &&
            abs(physical.y-lastPosition.y) <= GetSystemMetrics(SM_CYDOUBLECLK)/2 &&
            (hit.part != HTCLIENT || (GetClassLongPtrW(hit.window,GCL_STYLE) & CS_DBLCLKS))) {
            msg += 2;  // WM_*BUTTONDBLCLK follows the down/up pair.
            lastClick = nullptr;
        } else {
            lastClick = hit.window; lastButton = msg; lastPart = hit.part; lastTime = GetMessageTime(); lastPosition = physical;
        }
        if (!pressed.window) {
            pressed = hit;
            SetCapture(layer);
            if (!(GetWindowLongPtrW(hit.root,GWL_EXSTYLE) & WS_EX_NOACTIVATE) && !IsShellDesktopWindow(hit.root))
                SetForegroundWindow(hit.root);
        }
        if (msg == WM_LBUTTONDOWN && (hit.part == HTCAPTION || SizeHandle(hit.part)) && !IsZoomed(hit.root)) {
            if (auto w = Tracked(hit.root)) {
                draggingFrame = true;
                gripRect = w->world; gripAnchor = World(source);
                g_app->xrProjectedMove = true;
                if (hit.part == HTCAPTION) g_app->xrHeldWindow = hit.root;
                return;
            }
        }
    }
    if (draggingFrame && (msg == WM_MOUSEMOVE || msg == WM_LBUTTONUP)) {
        MoveFrame(source);
    } else {
        POINT at = hit.screen;
        if (wheel) {
            PostMessageW(hit.window,msg,wp,MAKELPARAM(at.x,at.y));
        } else if (hit.part == HTCLIENT) {
            ScreenToClient(hit.window,&at);
            LPARAM local = MAKELPARAM(at.x,at.y);
            // Our overview and minimap own their native capture after the press.
            if (hit.window == g_app->ov || hit.window == g_app->hud) {
                sendingLocal = true;
                SendMessageW(hit.window,msg,wp,local);
                sendingLocal = false;
            } else {
                PostMessageW(hit.window,msg,wp,local);
            }
        } else {
            PostMessageW(hit.root,NonClient(msg),MAKEWPARAM(hit.part,HIWORD(wp)),MAKELPARAM(at.x,at.y));
        }
    }
    if (Up(msg) && !(LOWORD(wp)&buttons)) Finish(layer);
}

LRESULT CALLBACK XrealPointer::WindowProc(HWND layer, UINT msg, WPARAM wp, LPARAM lp) {
    auto self = reinterpret_cast<XrealPointer*>(GetWindowLongPtrW(layer,GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        self = static_cast<XrealPointer*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(layer,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
    }
    if (self && activeLayer.load() == layer && g_app) {
        if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
        if (msg == WM_SETCURSOR) { SetCursor(self->cursor ? self->cursor : LoadCursorW(nullptr,IDC_ARROW)); return TRUE; }
        if (msg == WM_MOUSELEAVE) {
            if (self->hover) PostMessageW(self->hover,WM_MOUSELEAVE,0,0);
            self->hover = nullptr; self->trackingLeave = false;
        }
        if (msg == WM_CANCELMODE) self->Finish(layer);
        if (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) {
            POINT physical{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
            if (msg != WM_MOUSEWHEEL && msg != WM_MOUSEHWHEEL) ClientToScreen(layer,&physical);
            if (msg == WM_MOUSEMOVE && !self->trackingLeave) {
                TRACKMOUSEEVENT t{sizeof(t),TME_LEAVE,layer,0};
                self->trackingLeave = TrackMouseEvent(&t) != FALSE;
            }
            self->Dispatch(layer,msg,wp,physical);
            return 0;
        }
    }
    return DefWindowProcW(layer,msg,wp,lp);
}
#endif
