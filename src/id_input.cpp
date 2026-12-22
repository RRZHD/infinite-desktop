// Ввод: зум колесом, hook СКМ/колеса/тачпада
// Часть InfiniteDesktop.

#include "id_common.h"
#ifdef INFINITE_DESKTOP_XREAL
#include "id_xreal_pointer.h"
#include "id_xreal_room.h"
#endif

// ---------- Что под курсором ----------
static bool ClassIs(HWND h, const wchar_t* a, const wchar_t* b) {
    wchar_t cls[64] = {};
    GetClassNameW(h, cls, 64);
    return !lstrcmpW(cls, a) || !lstrcmpW(cls, b);
}

// Под курсором — рабочий стол? Решает КОРЕНЬ окна, а не его собственный класс: столом
// считается всё, что лежит внутри окна рабочего стола, — иконки, служебные слои и окно
// живых обоев (Wallpaper Engine, Lively: оно сидит внутри стола, и клик по «пустому
// столу» попадает именно в него).
// Проверять класс самого окна нельзя: SHELLDLL_DefView, SysListView32 и WorkerW есть и
// внутри обычного окна Проводника (представление папки, классический список файлов,
// панель адреса), а SysListView32 — в массе других программ. Стоило системе отдать под
// курсором такое окно — колесо зумило холст вместо прокрутки списка, а СКМ начинала
// панораму (issue #4: Проводник на Windows 10 с модами оболочки).
static bool IsDesktopClass(AppState& app, HWND h) {
    if (!h) return false;                     // окна нет — ввод не наш
    if (h == app.ov) return true;
    return IsShellDesktopWindow(GetAncestor(h, GA_ROOT));
}

// Под курсором — панель задач (основная или на втором мониторе)?
static bool IsTaskbar(HWND h) {
    HWND root = h ? GetAncestor(h, GA_ROOT) : nullptr;
    return root && ClassIs(root, L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd");
}

// ---------- Зум и панорама колесом (главный поток) ----------
// Меняет масштаб в `factor` раз с привязкой к точке pt (экранные координаты).
static void DoZoomFactor(AppState& app, double factor, POINT pt) {
    double cx = pt.x - app.vsX;       // клиентские координаты окна обзора
    double cy = pt.y - app.vsY;
    if (!app.overview && app.zoom >= 0.999) {
        // вход в обзор: якорь так, чтобы при z=1 ТОЧНО совпасть с реальными окнами.
        // Реальные окна ставятся по llround(камеры) — берём её же, иначе на входе/
        // выходе превью прыгают на ~1px.
        app.axCX = cx; app.axCY = cy;
        app.axWX = cx + app.vsX + (double)llround(app.camX);
        app.axWY = cy + app.vsY + (double)llround(app.camY);
    }
    double wx = OvWorldX(app, cx), wy = OvWorldY(app, cy);   // мир под точкой
    app.zoomTarget *= factor;
    if (app.zoomTarget > 1.0)      app.zoomTarget = 1.0;
    if (app.zoomTarget < ZOOM_MIN) app.zoomTarget = ZOOM_MIN;
    app.axWX = wx; app.axCX = cx;                        // переякорить на точку
    app.axWY = wy; app.axCY = cy;
}

// Панорама холста двухпальцевым скроллом (delta колеса/гориз.колеса).
// Холст следует за пальцами; вертикаль и горизонталь — независимо.
static void PanWheel(AppState& app, double dxDelta, double dyDelta) {
    if (app.overview) {
        app.axCX -= dxDelta * TP_WHEEL;
        app.axCY += dyDelta * TP_WHEEL;
    } else {
        app.targetX += dxDelta * TP_WHEEL;  // плавно через easing
        app.targetY -= dyDelta * TP_WHEEL;
    }
}

// Hook-поток только копит дельты (atomics), а масштаб, якорь зума и цель камеры меняет
// главный поток — здесь, в начале кадра. Раньше их правил сам hook-поток, пока главный
// читал и менял те же поля в кадре: кадр мог выйти с наполовину обновлённым якорем.
bool WheelInputPending(const AppState& app) {
    return app.wheelZoom.load(std::memory_order_relaxed) != 0 ||
           app.wheelPanX.load(std::memory_order_relaxed) != 0 ||
           app.wheelPanY.load(std::memory_order_relaxed) != 0;
}

void ApplyDragInput(AppState& app) {
    double dragDx = app.nav.PanScale() * app.dragDeltaX.exchange(0, std::memory_order_acq_rel);
    double dragDy = app.nav.PanScale() * app.dragDeltaY.exchange(0, std::memory_order_acq_rel);
    if (dragDx || dragDy) {
        if (app.overview) {
            // В обзоре СКМ двигает сам зум-вид (якорь).
            app.axCX += dragDx;
            app.axCY += dragDy;
        } else {
            // «Рука»: окна следуют за курсором, значит камера идёт в обратную сторону.
            app.camX -= dragDx;
            app.camY -= dragDy;
            app.targetX = app.camX;
            app.targetY = app.camY;
        }
    }
}

void ApplyWheelInput(AppState& app) {
    long z = app.wheelZoom.exchange(0, std::memory_order_acq_rel);
    if (z) {
        long long packed = app.wheelZoomPt.load(std::memory_order_acquire);
        POINT pt = { (LONG)(packed >> 32), (LONG)(int)(packed & 0xFFFFFFFFLL) };
        // Несколько шагов колеса между кадрами складываются в один множитель.
        DoZoomFactor(app, pow(ZOOM_STEP, z * (app.nav.zoomPercent / 100.0) / WHEEL_DELTA), pt);
    }
    long px = app.wheelPanX.exchange(0, std::memory_order_acq_rel);
    long py = app.wheelPanY.exchange(0, std::memory_order_acq_rel);
    if (px || py) PanWheel(app, px * app.nav.PanScale(), py * app.nav.PanScale());
}

// Требуем входа с внутренней части монитора и короткой остановки у края.
// Пока курсор не отошёл от края, нет повторов и смены действия при отпускании Alt.
EdgeAction EdgeGesture::Update(const Navigation& nav, RECT screen, POINT pt, bool alt, bool blocked, DWORD now) {
    using A = EdgeAction;
    const LONG l = pt.x - screen.left, r = screen.right - 1 - pt.x;
    const LONG t = pt.y - screen.top, b = screen.bottom - 1 - pt.y;
    if (min(min(l, r), min(t, b)) >= 8) {
        armed = true;
        pending = A::None;
        return A::None;
    }
    if (!armed) return A::None;
    if (blocked || !PtInRect(&screen, pt)) {
        *this = {};
        return A::None;
    }
    A action = A::None;
    if (alt && nav.edgeFocus) {
        if (l <= 1) action = A::Left;
        else if (r <= 1) action = A::Right;
        else if (t <= 1) action = A::Up;
        else if (b <= 1) action = A::Down;
    } else if (!alt && t < 4) {
        if (l < 4 && nav.hotOverview) action = A::Overview;
        if (r < 4 && nav.hotTasks) action = A::Tasks;
    }
    if (pending != A::None && action != pending) {
        // Отпускание Alt в верхнем углу не должно запускать Win+Tab.
        *this = {};
        return A::None;
    }
    if (action != pending) {
        pending = action;
        since = now;
    }
    if (action == A::None || now - since < 180) return A::None;
    *this = {};
    return action;
}

void PollScreenEdges(AppState& app) {
    if (!app.nav.hotOverview && !app.nav.hotTasks && !app.nav.edgeFocus) return;
    DWORD now = GetTickCount();
    if (now - app.lastEdgePoll < 30) return;
    app.lastEdgePoll = now;
#ifdef INFINITE_DESKTOP_XREAL
    if (XrealRoomActive()) { app.edge = {}; return; }
#endif
    POINT pt;
    MONITORINFO mi = { sizeof(mi) };
    if (!GetCursorPos(&pt) || !GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONULL), &mi)) {
        app.edge = {};
        return;
    }
    auto down = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
    bool blocked = app.dragging.load() || app.moveSizeHwnd || GetCapture() || down(VK_LBUTTON) ||
                   down(VK_RBUTTON) || down(VK_MBUTTON) || down(VK_CONTROL) || down(VK_SHIFT) ||
                   down(VK_LWIN) || down(VK_RWIN);
    switch (app.edge.Update(app.nav, mi.rcMonitor, pt, down(VK_MENU), blocked, now)) {
    case EdgeAction::Overview:
        if (!app.overview && app.zoomTarget == 1) {
            POINT center = { mi.rcWork.left + (mi.rcWork.right - mi.rcWork.left) / 2,
                             mi.rcWork.top + (mi.rcWork.bottom - mi.rcWork.top) / 2 };
            DoZoomFactor(app, 0.5, center);
        }
        break;
    case EdgeAction::Tasks: {
        INPUT keys[4] = {};
        for (auto& key : keys) key.type = INPUT_KEYBOARD;
        keys[0].ki.wVk = keys[3].ki.wVk = VK_LWIN;
        keys[1].ki.wVk = keys[2].ki.wVk = VK_TAB;
        keys[2].ki.dwFlags = keys[3].ki.dwFlags = KEYEVENTF_KEYUP;
        SendInput(4, keys, sizeof(INPUT));
        break;
    }
    case EdgeAction::Left:  FocusDir(app, -1, 0); break;
    case EdgeAction::Right: FocusDir(app, 1, 0); break;
    case EdgeAction::Up:    FocusDir(app, 0, -1); break;
    case EdgeAction::Down:  FocusDir(app, 0, 1); break;
    default: break;
    }
}

// Разбудить главный поток: в покое он спит до следующего сообщения, а атомарная запись
// его не будит — без этого реакция на колесо и СКМ запаздывала бы на период покоя.
static void WakeMain(AppState& app) {
    if (app.hud) PostMessageW(app.hud, WM_NULL, 0, 0);
}

// ---------- Глобальный hook СКМ/колеса ----------
bool HandleCanvasMouse(AppState& app, UINT msg, POINT at, HWND under, DWORD data, bool ctrl, bool alt) {
    switch (msg) {
    case WM_MBUTTONDOWN: {
        // Панораму берём над пустым столом / в обзоре / по Ctrl или Alt+СКМ — либо везде,
        // если включён режим «СКМ в любом окне» (настройки). Иначе над окном
        // приложения (Blender, браузер) СКМ уходит в само приложение.
        // Исключение для режима «в любом окне» — панель задач: средний клик по её
        // кнопкам (новый экземпляр, закрытие, моды Windhawk) должен доходить до неё.
        bool anywhere = app.mmbAnywhere.load(std::memory_order_relaxed) && !IsTaskbar(under);
        if (app.overview || ctrl || alt || anywhere || IsDesktopClass(app, under)) {
            app.dragDeltaX.store(0, std::memory_order_relaxed);
            app.dragDeltaY.store(0, std::memory_order_relaxed);
            app.dragging.store(true, std::memory_order_release);
            app.lastMouse.store((ULONGLONG(DWORD(at.x)) << 32) | DWORD(at.y));
            WakeMain(app);
            return 1;             // поглощаем только когда сами панорамим
        }
        break;                    // иначе СКМ — в приложение
    }
    case WM_MOUSEMOVE:
        if (app.dragging.load(std::memory_order_acquire)) {
            auto last = app.lastMouse.exchange((ULONGLONG(DWORD(at.x)) << 32) | DWORD(at.y));
            int dx = at.x - LONG(last >> 32);
            int dy = at.y - LONG(last);
            const int speed = alt ? 3 : 1;
            app.dragDeltaX.fetch_add(dx * speed, std::memory_order_relaxed);
            app.dragDeltaY.fetch_add(dy * speed, std::memory_order_relaxed);
            // НЕ поглощаем move — иначе системный курсор замирает на месте.
        }
        break;
    case WM_MOUSEWHEEL: {
        if (app.dragging.load(std::memory_order_acquire)) return 1;   // во время панорамы СКМ колесо не зумит
        int delta = (short)HIWORD(data);
        bool inOverview = app.overview;
        bool onDesk = inOverview || IsDesktopClass(app, under);
        if (!alt && (!onDesk || (under && under == app.settings))) break;
        // Колесо мыши отправляет >= WHEEL_DELTA на клик. Мелкая дельта тачпада — панорама.
        bool mouseWheel = (abs(delta) >= WHEEL_DELTA);
        if (ctrl || alt || mouseWheel) {                        // зум
            if (under) app.zoomSrc.store(under, std::memory_order_relaxed);   // для wall.log
            long long packed = (ULONGLONG(DWORD(at.x)) << 32) | DWORD(at.y);
            app.wheelZoomPt.store(packed, std::memory_order_release);
            // Ctrl+Alt — обычный зум поверх приложений. Один Alt ускоряет даже мелкие шаги.
            app.wheelZoom.fetch_add(delta * (alt && !ctrl ? 3 : 1), std::memory_order_acq_rel);
        } else {
            app.wheelPanY.fetch_add(delta, std::memory_order_relaxed);   // 2 пальца верт. => панорама
        }
        WakeMain(app);
        return 1;
    }
    case WM_MOUSEHWHEEL: {
        if (app.dragging.load(std::memory_order_acquire)) return 1;   // во время панорамы СКМ колесо не зумит
        bool onDesk = app.overview || IsDesktopClass(app, under);
        if (onDesk) {                                                 // 2 пальца гориз.
            app.wheelPanX.fetch_add((short)HIWORD(data), std::memory_order_relaxed);
            WakeMain(app);
            return 1;
        }
        break;
    }
    case WM_MBUTTONUP:
        if (app.dragging.load(std::memory_order_acquire)) {
            app.dragging.store(false, std::memory_order_release);
            return 1;
        }
        break;
    }
    return false;
}

LRESULT CALLBACK MouseProc(int code, WPARAM wp, LPARAM lp) {
    AppState& app = *g_app;
    if (code == HC_ACTION) {
        MSLLHOOKSTRUCT* m = (MSLLHOOKSTRUCT*)lp;
#ifdef INFINITE_DESKTOP_XREAL
        if (HWND layer = XrealPointerLayer(m->pt)) {
            if (wp == WM_MOUSEWHEEL || wp == WM_MOUSEHWHEEL) {
                WPARAM keys = MAKEWPARAM(XrealMouseKeys(), HIWORD(m->mouseData));
                PostMessageW(layer, UINT(wp), keys, MAKELPARAM(m->pt.x, m->pt.y));
                return 1;
            }
            return CallNextHookEx(app.mouseHook, code, wp, lp);
        }
#endif
#ifdef INFINITE_DESKTOP_XREAL
        switch (wp) {
        case WM_LBUTTONDOWN:
        case WM_LBUTTONUP:
            // Snapshot the hit before the native move loop begins. All application
            // state and cross-process hit testing stay on the main thread.
            if (app.hud) PostMessageW(app.hud, WM_XR_GRIP,
                wp == WM_LBUTTONDOWN ? reinterpret_cast<WPARAM>(WindowFromPoint(m->pt)) : 0,
                MAKELPARAM(m->pt.x, m->pt.y));
            break;
        }
#endif
        HWND under = nullptr;
        if (wp == WM_MBUTTONDOWN || wp == WM_MOUSEWHEEL || wp == WM_MOUSEHWHEEL)
            under = WindowFromPoint(m->pt);
        bool ctrl = (wp == WM_MBUTTONDOWN || wp == WM_MOUSEWHEEL) && (GetAsyncKeyState(VK_CONTROL) & 0x8000);
        bool alt = (wp == WM_MBUTTONDOWN || wp == WM_MOUSEWHEEL || app.dragging.load()) &&
                   (GetAsyncKeyState(VK_MENU) & 0x8000);
        if (HandleCanvasMouse(app, UINT(wp), m->pt, under, m->mouseData, ctrl, alt)) return 1;
    }
    return CallNextHookEx(app.mouseHook, code, wp, lp);
}
