// Тесты InfiniteDesktop. Сборка и запуск: build.bat test
//
// Собираются с теми же модулями src\*.cpp, что и программа (без main.cpp). Проверяют
// логику, которой не нужен запущенный холст: геометрию парковки, выбор окна по
// направлению, файлы раскладки/хоткеев/закладок и сохранность места окна на холсте при
// сворачивании и пересборке списка. Чужие окна тесты только читают и никуда не двигают;
// своё тестовое окно создают сами. Файлы пишутся во временный каталог (LOCALAPPDATA
// подменяется), настоящие настройки не затрагиваются.
//
// Режим снимков — tests.exe --shot <масштаб> <каталог>: рисует окно настроек и миникарту
// в заданном масштабе интерфейса и сохраняет PNG (проверка вёрстки на 150/200 % без
// смены масштаба в системе).

#include "../src/id_common.h"
#include <cstdio>

static int g_checks = 0, g_failed = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_failed; \
    wprintf(L"  FAIL %hs:%d  %hs\n", __FILE__, __LINE__, #cond); } } while (0)
static void Section(const wchar_t* name) { wprintf(L"%s\n", name); }

// ---------- Геометрия ----------
static void TestParkPosition() {
    Section(L"ParkPosition");
    const RECT scr = { 0, 0, 1920, 1080 };
    int x, y;
    x = 5000; y = 300;  ParkPosition(scr, 800, 600, x, y);      // далеко справа
    CHECK(x == 1919 && y == 300);                               // левый край на 1 px в кадре
    x = -9000; y = 300; ParkPosition(scr, 800, 600, x, y);      // далеко слева
    CHECK(x == -799 && y == 300);                               // правый край на 1 px в кадре
    x = 100; y = 4000;  ParkPosition(scr, 800, 600, x, y);      // снизу
    CHECK(x == 100 && y == 1079);
    x = 100; y = -4000; ParkPosition(scr, 800, 600, x, y);      // сверху
    CHECK(x == 100 && y == -599);
    x = 5000; y = 5000; ParkPosition(scr, 800, 600, x, y);      // по диагонали — в угол
    CHECK(x == 1919 && y == 1079);
    x = 200; y = 150;   ParkPosition(scr, 800, 600, x, y);      // в кадре — не трогаем
    CHECK(x == 200 && y == 150);
    const RECT multi = { -1920, 0, 1920, 1080 };                // второй монитор слева
    x = -9000; y = 0;   ParkPosition(multi, 800, 600, x, y);
    CHECK(x == -1920 - 800 + 1);
}

static void TestPickFocusTarget() {
    Section(L"PickFocusTarget");
    // 0 — активное окно в центре; 1 — прямо справа; 2 — справа ближе, но по диагонали; 3 — слева
    std::vector<RECT> w = {
        { 0, 0, 100, 100 }, { 600, 0, 700, 100 }, { 400, 400, 500, 500 }, { -500, 0, -400, 100 } };
    CHECK(PickFocusTarget(w, 0, 50, 50, 1, 0) == 1);     // прямо стоящее выигрывает у диагонального
    CHECK(PickFocusTarget(w, 0, 50, 50, -1, 0) == 3);
    CHECK(PickFocusTarget(w, 0, 50, 50, 0, 1) == 2);     // вниз — только диагональное
    CHECK(PickFocusTarget(w, 0, 50, 50, 0, -1) == -1);   // сверху никого
    std::vector<RECT> one = { { 0, 0, 100, 100 } };
    CHECK(PickFocusTarget(one, 0, 50, 50, 1, 0) == -1);  // само себя не выбирает
    CHECK(PickFocusTarget(one, -1, -500, 50, 1, 0) == 0);   // не от окна, а от центра экрана
}

// ---------- Сопоставление раскладки ----------
static SavedWin Saved(const wchar_t* exe, const wchar_t* cls, const wchar_t* title, LONG x) {
    SavedWin s; s.exe = exe; s.cls = cls; s.title = title; s.world = { x, 0, x + 10, 10 }; s.used = false;
    return s;
}
static void TestMatchSavedLayout() {
    Section(L"MatchSavedLayout");
    // Один класс окна у разных программ (Chromium/Electron) — раньше путались.
    std::vector<SavedWin> saved = {
        Saved(L"code.exe",   L"Chrome_WidgetWin_1", L"main.cpp - Code", 100),
        Saved(L"chrome.exe", L"Chrome_WidgetWin_1", L"Inbox - Chrome",  200),
        Saved(L"chrome.exe", L"Chrome_WidgetWin_1", L"Docs - Chrome",   300) };
    std::vector<WinKeyId> keys = {
        { L"chrome.exe", L"Chrome_WidgetWin_1", L"New Tab - Chrome" },   // заголовок сменился
        { L"code.exe",   L"Chrome_WidgetWin_1", L"other.cpp - Code" },   // заголовок сменился
        { L"chrome.exe", L"Chrome_WidgetWin_1", L"Docs - Chrome" },      // точное совпадение
        { L"slack.exe",  L"Chrome_WidgetWin_1", L"Slack" } };            // программы нет в файле
    std::vector<int> m = MatchSavedLayout(saved, keys);
    CHECK(m[2] == 2);        // точное совпадение берётся первым проходом
    CHECK(m[0] == 1);        // оставшаяся запись chrome — по программе и классу
    CHECK(m[1] == 0);        // code получает своё место, а не место chrome
    CHECK(m[3] == -1);       // чужая программа с тем же классом места не получает
    CHECK(saved[0].used && saved[1].used && saved[2].used);

    // Запись старого формата (без программы) подходит по классу — как раньше.
    std::vector<SavedWin> legacy = { Saved(L"", L"Notepad", L"a.txt - Notepad", 500) };
    std::vector<WinKeyId> k2 = { { L"notepad.exe", L"Notepad", L"b.txt - Notepad" },
                                 { L"notepad.exe", L"Notepad", L"c.txt - Notepad" } };
    std::vector<int> m2 = MatchSavedLayout(legacy, k2);
    CHECK(m2[0] == 0 && m2[1] == -1);   // одна запись — одному окну
}

// ---------- Файлы ----------
static std::wstring g_tmp;   // временный каталог вместо %LOCALAPPDATA%
static void UseTempConfigDir() {
    wchar_t t[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, t);
    g_tmp = std::wstring(t) + L"InfiniteDesktopTests_" + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(g_tmp.c_str(), nullptr);
    SetEnvironmentVariableW(L"LOCALAPPDATA", g_tmp.c_str());
}
static void RemoveTempConfigDir() {
    for (const wchar_t* f : { L"layout.txt", L"layout.txt.tmp", L"hotkeys.txt", L"marks.txt", L"ui.txt",
                              L"session.txt", L"wall.log" })
        DeleteFileW(ConfigPath(f).c_str());
#ifdef INFINITE_DESKTOP_XREAL
    RemoveDirectoryW((g_tmp + L"\\InfiniteDesktopXreal").c_str());
#else
    RemoveDirectoryW((g_tmp + L"\\InfiniteDesktop").c_str());
#endif
    RemoveDirectoryW(g_tmp.c_str());
}
static void WriteFileText(const wchar_t* name, const char* text) {
    std::ofstream f(ConfigPath(name).c_str(), std::ios::binary | std::ios::trunc);
    f.write(text, (std::streamsize)strlen(text));
}

static LRESULT CALLBACK TestWndProc(HWND h, UINT m, WPARAM w, LPARAM l) { return DefWindowProcW(h, m, w, l); }
static HWND MakeTestWindow(const wchar_t* title, bool visible) {
    static bool reg = false;
    if (!reg) {
        WNDCLASSW c = {};
        c.lpfnWndProc = TestWndProc; c.hInstance = GetModuleHandleW(nullptr);
        c.lpszClassName = L"InfiniteDesktopTestWindow";
        c.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        RegisterClassW(&c);
        reg = true;
    }
    HWND h = CreateWindowExW(0, L"InfiniteDesktopTestWindow", title, WS_OVERLAPPEDWINDOW,
                             200, 200, 320, 160, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (h && visible) ShowWindow(h, SW_SHOWNOACTIVATE);
    return h;
}

static TrackedWin FakeWin(HWND h, RECT world) {
    TrackedWin w;
    w.hwnd = h; w.world = world; w.vm = { 0, 0, 0, 0 }; w.pinned = false;
    return w;
}

static void TestLayoutFile() {
    Section(L"layout.txt");
    AppState app;
    HWND a = MakeTestWindow(L"First\twith tab", false), b = MakeTestWindow(L"Second", false);
    app.wins.push_back(FakeWin(a, { -5000, 120, -4200, 720 }));
    app.wins.push_back(FakeWin(b, { 30000, -900, 30640, -420 }));
    HWND c = MakeTestWindow(L"Minimized one", false);
    app.away.push_back({ c, { 7, 8, 9, 10 }, false, false, { 0, 0 } });   // свёрнутые тоже сохраняются
    SaveLayout(app);
    CHECK(GetFileAttributesW(ConfigPath(L"layout.txt.tmp").c_str()) == INVALID_FILE_ATTRIBUTES);   // временный убран

    AppState in;
    LoadLayout(in);
    CHECK(in.saved.size() == 3);
    if (in.saved.size() == 3) {
        CHECK(in.saved[0].world.left == -5000 && in.saved[0].world.bottom == 720);
        CHECK(in.saved[0].cls == L"InfiniteDesktopTestWindow");
        CHECK(in.saved[0].title == L"First\twith tab");            // заголовок — остаток строки
        wchar_t module[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, module, MAX_PATH);
        const wchar_t* name = wcsrchr(module, L'\\');
        CHECK(name && _wcsicmp(in.saved[0].exe.c_str(), name + 1) == 0);
        CHECK(in.saved[1].world.left == 30000 && in.saved[1].world.top == -900);
        CHECK(in.saved[1].title == L"Second");
        CHECK(in.saved[2].title == L"Minimized one" && in.saved[2].world.left == 7);
    }
    DestroyWindow(a); DestroyWindow(b); DestroyWindow(c);

    // Старый формат: без заголовка версии и без поля программы.
    WriteFileText(L"layout.txt", "10\t20\t30\t40\tNotepad\tUntitled - Notepad\r\nbroken line\n\n");
    AppState old;
    LoadLayout(old);
    CHECK(old.saved.size() == 1);
    if (old.saved.size() == 1) {
        CHECK(old.saved[0].exe.empty() && old.saved[0].cls == L"Notepad");
        CHECK(old.saved[0].title == L"Untitled - Notepad" && old.saved[0].world.right == 30);
    }
}

static void TestHotkeysFile() {
    Section(L"hotkeys.txt");
    // Формат v1 (4 места): ids 15…18 — «запомнить 1…4», 19…22 — «перейти 1…4». В v2 мест 9,
    // и те же id значат другое — старый файл должен мигрировать, а не лечь мимо.
    const int oldMark1 = HK_FOCUS_DOWN + 1, oldGoto1 = oldMark1 + 4;
    std::string v1;
    v1 += std::to_string(HK_HOME) + " " + std::to_string(MOD_CONTROL | MOD_SHIFT) + " " + std::to_string('J') + "\n";
    for (int i = 0; i < 4; ++i) {
        v1 += std::to_string(oldMark1 + i) + " " + std::to_string(MOD_WIN | MOD_SHIFT) + " " + std::to_string('1' + i) + "\n";
        v1 += std::to_string(oldGoto1 + i) + " " + std::to_string(MOD_WIN) + " " + std::to_string('1' + i) + "\n";
    }
    WriteFileText(L"hotkeys.txt", v1.c_str());
    AppState app;
    InitDefaultKeys(app);
    LoadHotkeys(app);
    CHECK(app.keys[HK_HOME].mods == (MOD_CONTROL | MOD_SHIFT) && app.keys[HK_HOME].vk == 'J');
    CHECK(app.keys[HK_MARK1].mods == (MOD_WIN | MOD_SHIFT) && app.keys[HK_MARK1].vk == '1');
    CHECK(app.keys[HK_GOTO1].mods == MOD_WIN && app.keys[HK_GOTO1].vk == '1');
    CHECK(app.keys[HK_MARK9].mods == (MOD_WIN | MOD_SHIFT) && app.keys[HK_MARK9].vk == '9');   // группа согласована
    CHECK(app.keys[HK_GOTO9].mods == MOD_WIN && app.keys[HK_GOTO9].vk == '9');
    CHECK(app.keys[HK_LEFT].vk == VK_LEFT);   // не упомянутое в файле — по умолчанию

    // Повреждённый файл не должен портить привязки.
    WriteFileText(L"hotkeys.txt", "v2\nabc\n9999 1 2\n-5 1 2\n");
    AppState bad;
    InitDefaultKeys(bad);
    LoadHotkeys(bad);
    CHECK(bad.keys[HK_HOME].vk == 'H' && bad.keys[HK_GOTO5].vk == '5');
}

static void TestMarksFile() {
    Section(L"marks.txt");
    AppState app;
    app.targetX = -12345.4; app.targetY = 678.6;
    SetMark(app, 0);
    app.targetX = 5; app.targetY = 6;
    SetMark(app, 8);
    SetMark(app, 9);      // вне диапазона — игнорируется
    AppState in;
    LoadMarks(in);
    CHECK(in.marks[0].set && in.marks[0].x == -12345.0 && in.marks[0].y == 679.0);
    CHECK(in.marks[8].set && in.marks[8].x == 5.0);
    CHECK(!in.marks[1].set);
    in.targetX = 0; in.targetY = 0;
    GotoMark(in, 0);
    CHECK(in.targetX == -12345.0 && in.targetY == 679.0);
    GotoMark(in, 3);      // не задана — камера на месте
    CHECK(in.targetX == -12345.0);
}

static void TestSessionFile() {
    Section(L"session.txt (recovery after an unclean exit)");
    DeleteFileW(ConfigPath(L"session.txt").c_str());
    // Обычный запуск: Snap был включён, иконки были видны — это и записано в файл сеанса.
    AppState first;
    first.prevWinArranging = TRUE; first.iconsWereVisible = true;
    BeginSession(first);
    CHECK(GetFileAttributesW(ConfigPath(L"session.txt").c_str()) != INVALID_FILE_ATTRIBUTES);
    CHECK(first.prevWinArranging == TRUE && first.iconsWereVisible);

    // Процесс сняли. Следующий запуск застаёт систему в «нашем» состоянии: Snap выключен,
    // иконки спрятаны. Без файла он принял бы это за исходное и ничего не вернул бы.
    AppState second;
    second.prevWinArranging = FALSE; second.iconsWereVisible = false;
    second.iconsWin = (HWND)(INT_PTR)1;     // окно иконок «найдено»; само окно тесту не нужно
    BeginSession(second);
    CHECK(second.prevWinArranging == TRUE);   // при выходе Snap будет включён
    CHECK(second.iconsWereVisible);           // и иконки показаны
    CHECK(!second.iconsLayerOurs);            // слоя иконок нет — возвращать нечего

    // Чистый выход убирает файл; следующий запуск верит тому, что застал.
    EndSession();
    CHECK(GetFileAttributesW(ConfigPath(L"session.txt").c_str()) == INVALID_FILE_ATTRIBUTES);
    AppState third;
    third.prevWinArranging = FALSE; third.iconsWereVisible = false;
    BeginSession(third);
    CHECK(third.prevWinArranging == FALSE && !third.iconsWereVisible);   // пользователь сам выключил Snap
    EndSession();
}

// ---------- Сохранность места окна на холсте ----------
static TrackedWin* Find(AppState& app, HWND h) {
    for (auto& w : app.wins) if (w.hwnd == h) return &w;
    return nullptr;
}
static void Pump(DWORD ms) {
    DWORD end = GetTickCount() + ms;
    MSG m;
    while ((LONG)(end - GetTickCount()) > 0) {
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
        Sleep(10);
    }
}

static void TestWindowKeepsPlace() {
    Section(L"window keeps its place (minimize, rebuild)");
    AppState app;
    g_app = &app;                     // EnumWindows-колбэки берут состояние отсюда
    UpdateVirtualScreen(app);
    app.hudVisible = false;           // без превью — у тестов нет окна миникарты
    HWND h = MakeTestWindow(L"InfiniteDesktop test window", true);
    Pump(150);
    RebuildWindowList(app);           // только читает положение окон, ничего не двигает
    TrackedWin* w = Find(app, h);
    CHECK(w != nullptr);
    if (!w) { DestroyWindow(h); g_app = nullptr; return; }

    // Изображаем парковку: настоящее место окна — далеко на холсте, а на экране оно стоит
    // там, куда его «припарковали» (берём фактическую позицию, окно не двигаем).
    RECT r; GetWindowRect(h, &r);
    const RECT farWorld = { 40000, 30000, 40000 + (r.right - r.left), 30000 + (r.bottom - r.top) };
    auto park = [&](TrackedWin& t) { t.world = farWorld; t.parkedOff = true; t.parkedPos = { r.left, r.top }; t.pinned = true; };
    park(*w);

    // 1. Пересборка списка (Ctrl+Alt+R) — место и закрепление сохраняются.
    RebuildWindowList(app);
    w = Find(app, h);
    CHECK(w && w->world.left == 40000 && w->world.top == 30000 && w->parkedOff && w->pinned);

    // 2. Свернули (как Win+D) и развернули — то же.
    ShowWindow(h, SW_SHOWMINNOACTIVE);
    Pump(400);
    SyncWorldFromScreen(app);
    CHECK(Find(app, h) == nullptr);                       // свёрнутое из списка уходит
    CHECK(!app.away.empty());                             // …но помнится
    ShowWindow(h, SW_SHOWNOACTIVATE);
    Pump(400);
    AddNewWindows(app);
    w = Find(app, h);
    CHECK(w && w->world.left == 40000 && w->world.top == 30000 && w->parkedOff && w->pinned);
    bool stillAway = false;
    for (auto& a : app.away) if (a.hwnd == h) stillAway = true;
    CHECK(!stillAway);

    // 3. Окно было в кадре (не на парковке): после сворачивания его место берётся с экрана.
    if (w) { w->parkedOff = false; w->world = { r.left, r.top, r.right, r.bottom }; w->pinned = false; }
    ShowWindow(h, SW_SHOWMINNOACTIVE);
    Pump(400);
    SyncWorldFromScreen(app);
    app.camX = 1000; app.camY = 0;                        // камера уехала, пока окно свёрнуто
    ShowWindow(h, SW_SHOWNOACTIVATE);
    Pump(400);
    AddNewWindows(app);
    w = Find(app, h);
    CHECK(w && w->world.left == r.left + 1000 && !w->parkedOff);   // мир = экран + камера

    // 4. Закрытое окно забывается совсем.
    DestroyWindow(h);
    CHECK(PruneDeadWindows(app));
    CHECK(Find(app, h) == nullptr);
    SyncWorldFromScreen(app);
    for (auto& a : app.away) CHECK(a.hwnd != h);
    g_app = nullptr;
}

static void TestWheelInput() {
    Section(L"wheel input is applied on the main thread");
    AppState app;
    app.vsX = 0; app.vsY = 0; app.vsW = 1920; app.vsH = 1080;
    CHECK(!WheelInputPending(app));
    // То, что делает hook-поток: копит дельту и точку.
    app.wheelZoomPt.store(((long long)-300 << 32) | (unsigned int)-200);
    app.wheelZoom.fetch_add(-WHEEL_DELTA);
    app.wheelZoom.fetch_add(-WHEEL_DELTA);
    CHECK(WheelInputPending(app));
    ApplyWheelInput(app);
    CHECK(!WheelInputPending(app));
    CHECK(fabs(app.zoomTarget - 1.0 / (ZOOM_STEP * ZOOM_STEP)) < 1e-9);   // два шага сложились
    CHECK(app.axCX == -300.0 && app.axCY == -200.0);                      // отрицательные координаты целы
    app.wheelPanX.fetch_add(100); app.wheelPanY.fetch_add(-50);
    ApplyWheelInput(app);
    CHECK(app.targetX == 100 * TP_WHEEL && app.targetY == 50 * TP_WHEEL);
}

static void TestNavigation() {
    Section(L"navigation settings, modifiers and fractional deltas");
    AppState app;
    WriteFileText(L"ui.txt", "corner 3\nglide 0\n");
    LoadUiCfg(app);
    CHECK(app.corner == 3 && !app.glideEnabled && app.nav.zoomPercent == 100);
    CHECK(!app.nav.hotOverview && !app.nav.hotTasks && app.nav.edgeFocus && !app.nav.rightZoom);
    app.nav = { 150, 25, true, true, true, false };
    SaveUiCfg(app);
    AppState copy;
    LoadUiCfg(copy);
    CHECK(copy.nav.zoomPercent == 150 && copy.nav.panPercent == 25);
    CHECK(copy.nav.hotTasks && copy.nav.hotOverview && copy.nav.rightZoom && !copy.nav.edgeFocus);
    CHECK(!copy.glideEnabled && copy.corner == 3);
    WriteFileText(L"ui.txt", "zoomPercent -10\npanPercent 999\n");
    LoadUiCfg(copy);
    CHECK(copy.nav.zoomPercent == 25 && copy.nav.panPercent == 300);

    ScopedWindow window(MakeTestWindow(L"wheel target", false));
    auto wheel = [&](int delta, bool ctrl, bool alt) {
        return HandleCanvasMouse(app, WM_MOUSEWHEEL, {-250, 375}, window, MAKELONG(0, delta), ctrl, alt);
    };
    CHECK(!wheel(-120, false, false) && !wheel(-120, true, false));
    CHECK(!WheelInputPending(app));
    CHECK(wheel(-120, true, true) && wheel(-40, false, true));
    ApplyWheelInput(app);
    CHECK(fabs(app.zoomTarget - pow(ZOOM_STEP, -3)) < 1e-9);
    CHECK(app.zoom == 1 && app.axCX == -250 && app.axCY == 375);
    CHECK(wheel(120, false, true));
    ApplyWheelInput(app);
    CHECK(app.zoomTarget == 1);
    CHECK(!HandleCanvasMouse(app, WM_MBUTTONDOWN, {10,20}, window, 0, false, false));
    CHECK(HandleCanvasMouse(app, WM_MBUTTONDOWN, {10,20}, window, 0, false, true));
    CHECK(wheel(-120, true, true) && !WheelInputPending(app));
    HandleCanvasMouse(app, WM_MOUSEMOVE, {11,18}, window, 0, false, true);
    ApplyDragInput(app);
    CHECK(app.camX == -0.75 && app.camY == 1.5);
    HandleCanvasMouse(app, WM_MOUSEMOVE, {12,18}, window, 0, false, false);
    CHECK(HandleCanvasMouse(app, WM_MBUTTONUP, {12,18}, window, 0, false, false));
    ApplyDragInput(app);
    CHECK(!app.dragging && app.camX == -1 && app.targetX == app.camX);
    app.overview = true;
    app.settings = window;
    CHECK(!wheel(20, false, false) && !WheelInputPending(app));
    app.settings = nullptr;
    const double x = app.axCX, y = app.axCY;
    CHECK(wheel(20, false, false));
    ApplyWheelInput(app);
    CHECK(app.axCX == x && app.axCY == y + 5 * TP_WHEEL);
    CHECK(HandleCanvasMouse(app, WM_MBUTTONDOWN, {12,18}, window, 0, true, false));
    HandleCanvasMouse(app, WM_MOUSEMOVE, {16,18}, window, 0, true, false);
    ApplyDragInput(app);
    CHECK(app.axCX == x + 1 && app.camX == -1);
}

static void TestEdges() {
    Section(L"monitor edges, dwell, drag suppression and rearming");
    using A = EdgeAction;
    Navigation nav;
    EdgeGesture gesture;
    const RECT screen = {-1920, -100, 0, 980};
    auto step = [&](POINT p, DWORD now, bool alt = false, bool blocked = false) {
        return gesture.Update(nav, screen, p, alt, blocked, now);
    };
    POINT inside{-800, 300}, tl{-1920,-100}, tr{-1,-100};
    step(inside, 0);
    CHECK(step(tl, 10) == A::None && step(tl, 300) == A::None);
    nav.hotOverview = nav.hotTasks = true;
    CHECK(step(tl, 500) == A::None && step(tl, 600) == A::None);
    CHECK(step(tl, 700) == A::Overview);
    CHECK(step(tl, 1200) == A::None && step(tl, 1500, true) == A::None);
    step(inside, 2000);
    step(tr, 2100);
    CHECK(step(tr, 2300) == A::Tasks);
    for (auto item : { std::pair<POINT,A>{{-1920,10}, A::Left}, {{-1,300}, A::Right},
                       {{-800,-100}, A::Up}, {{-500,979}, A::Down} }) {
        step(inside, 0);
        CHECK(step(item.first, 20, true) == A::None);
        CHECK(step(item.first, 250, true) == item.second);
        CHECK(step(item.first, 600, true) == A::None);
    }
    step(inside, 0);
    step(tl, 10, true, true);
    CHECK(step(tl, 30) == A::None && step(tl, 330) == A::None);
    step(inside, 0);
    step(tr, 20, true);
    CHECK(step(tr, 240, true) == A::Right);
    step(inside, 0);
    step(tr, 10, true);
    CHECK(step(tr, 20, false) == A::None && step(tr, 450) == A::None);
    nav.edgeFocus = false;
    step(inside, 0);
    step(tr, 20, true);
    CHECK(step(tr, 240, true) == A::None);
}

static void TestGlideSurfaces() {
    Section(L"glide overlays track their owner, independent dialogs stay fixed");
    AppState app;
    app.vsW = 1920; app.vsH = 1080;
    ScopedWindow owner(MakeTestWindow(L"surface", false));
    RECT r = {};
    CHECK(GetWindowRect(owner, &r));
    ScopedWindow panel(CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"STATIC", L"",
        WS_POPUP, r.left, r.top, 80, 60, owner, nullptr, GetModuleHandleW(nullptr), nullptr));
    ScopedWindow dialog(CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"Dialog",
        WS_POPUP, r.left, r.top, 80, 60, owner, nullptr, GetModuleHandleW(nullptr), nullptr));
    CHECK(panel && dialog);
    RECT world = r;
    OffsetRect(&world, 450, -100);
    app.wins.push_back(FakeWin(owner, world));
    auto& w = app.wins.front();
    RECT overlay = {r.left + 5, r.top + 10, r.left + 85, r.top + 70};
    CHECK(!GlideOverlayWorld(app, dialog, overlay));
    w.glideFixed = true;
    CHECK(!GlideOverlayWorld(app, panel, overlay));
    w.glideFixed = false;
    CHECK(GlideOverlayWorld(app, panel, overlay));
    CHECK(overlay.left == world.left + 5 && overlay.top == world.top + 10);
    std::vector<GlideMove> moves;
    w.glideDeferred = true;
    app.camX = 25; app.camY = -7;
    PlanGlideMoves(app, moves);
    CHECK(moves.empty());
    w.glideDeferred = false;
    PlanGlideMoves(app, moves);
    CHECK(moves.size() == 1 && moves[0].x == world.left - 25 && moves[0].y == world.top + 7);
}

// ---------- Тень окна ----------
static void TestShadowBitmap() {
    Section(L"window shadow matches the measured Windows shadow");
    std::vector<DWORD> px; int sw = 0, sh = 0; RECT pad = {};
    // Небольшое окно: картинка 1:1, поля — по длине снятых профилей (неактивное окно).
    BuildShadowBitmap(500, 300, false, false, 1.0, px, sw, sh, pad);
    CHECK(pad.left == 40 && pad.top == 13);                       // длины таблиц сбоку и сверху
    CHECK(sw == 500 + pad.left + pad.right && sh == 300 + pad.top + pad.bottom);   // без уменьшения
    auto a = [&](int x, int y) { return (int)(px[(size_t)(y + pad.top) * sw + (x + pad.left)] >> 24); };   // x,y — от угла рамки
    CHECK(abs(a(-1, 150) - 28) <= 1);          // вплотную слева от рамки, посередине высоты: как у Windows
    CHECK(abs(a(-10, 150) - 11) <= 1);         // в 10 px слева
    CHECK(abs(a(250, 300) - 56) <= 2);         // вплотную под окном
    CHECK(abs(a(250, 330) - 22) <= 2);         // в 31 px под окном
    CHECK(abs(a(250, -1) - 16) <= 1);          // вплотную над окном — тень смещена вниз, сверху её мало
    CHECK(a(250, -13) <= 1 && a(-40, 150) <= 1);                  // у края полей тень сошла на нет
    CHECK(a(250, 150) == 0);                   // под серединой окна тени нет (её закрывает само окно)
    CHECK(a(2, 298) > 20);                     // …а у кромки есть: её видно в скруглённом углу
    size_t coloured = 0;
    for (DWORD p : px) if (p & 0x00FFFFFF) ++coloured;
    CHECK(coloured == 0);                      // чистый чёрный с альфой
    // У активного окна тень сильнее.
    std::vector<DWORD> pa; int aw = 0, ah = 0; RECT apad = {};
    BuildShadowBitmap(500, 300, true, false, 1.0, pa, aw, ah, apad);
    CHECK((int)(pa[(size_t)(300 + apad.top) * aw + (250 + apad.left)] >> 24) > a(250, 300) + 15);
    // Маленькое окно: источник превью не меньше допустимого системой, лишнее — прозрачные поля.
    BuildShadowBitmap(60, 20, false, false, 1.0, px, sw, sh, pad);
    CHECK(sw >= 220 && sh >= 110);
    CHECK(pad.right == sw - 60 - pad.left && pad.bottom == sh - 20 - pad.top);
    // Большое окно: уменьшенная картинка, поля согласованы с её размером.
    BuildShadowBitmap(3440, 1400, false, false, 1.0, px, sw, sh, pad);
    CHECK(sw < 3440 && (3440 + pad.left + pad.right) % sw == 0);
    CHECK((size_t)sw * sh <= 450000);
    // У окна с тёмным заголовком тень примерно вдвое сильнее — как рисует Windows.
    {
        std::vector<DWORD> pd; int dw = 0, dh = 0; RECT dpad = {};
        BuildShadowBitmap(500, 300, false, true, 1.0, pd, dw, dh, dpad);
        auto da = [&](int x, int y) { return (int)(pd[(size_t)(y + dpad.top) * dw + (x + dpad.left)] >> 24); };
        CHECK(abs(da(-1, 150) - 63) <= 2 && abs(da(250, 300) - 111) <= 3 && abs(da(250, -1) - 39) <= 2);
        BuildShadowBitmap(500, 300, true, true, 1.0, pd, dw, dh, dpad);
        CHECK(abs(da(-1, 150) - 91) <= 2 && abs(da(250, 300) - 151) <= 3);
        const std::vector<ShadowLayer>& DL = ShadowLayers(false, true);
        double keep = 1.0;
        for (auto& l : DL) if (l.db >= 1) keep *= (1.0 - l.alpha);
        CHECK(fabs((1.0 - keep) * 255.0 - 111) <= 2.5);
    }
    // Та же тень контурами (для Direct2D): суммарное затемнение у кромок — как в профиле.
    for (int act = 0; act < 2; ++act) {
        const std::vector<ShadowLayer>& L = ShadowLayers(act != 0, false);
        auto total = [&](int side, float d) {      // 0 сбоку, 1 сверху, 2 снизу; d — px от рамки
            double keep = 1.0;
            for (auto& l : L) { float reach = side == 0 ? l.dl : side == 1 ? l.dt : l.db; if (reach >= d) keep *= (1.0 - l.alpha); }
            return (1.0 - keep) * 255.0;
        };
        const double side1 = act ? 41 : 28, top1 = act ? 27 : 16, bot1 = act ? 78 : 56, bot31 = act ? 34 : 22;
        CHECK(fabs(total(0, 1) - side1) <= 2.5);
        CHECK(fabs(total(1, 1) - top1) <= 2.5);
        CHECK(fabs(total(2, 1) - bot1) <= 2.5);
        CHECK(fabs(total(2, 31) - bot31) <= 2.5);
        CHECK(total(0, 60) < 1.0 && total(2, 90) < 1.0);          // вдали тени нет
    }
    // Масштаб 200 %: тень вдвое шире.
    BuildShadowBitmap(500, 300, false, false, 2.0, px, sw, sh, pad);
    CHECK(pad.left == 80 && pad.top == 26);
}

// ---------- Перетаскивание окна в обзоре ----------
static void TestOverviewDrag() {
    Section(L"dragging a window in the overview follows the cursor exactly");
    AppState app;
    g_app = &app;
    WNDCLASSW c = {};
    c.lpfnWndProc = OvProc; c.hInstance = GetModuleHandleW(nullptr); c.lpszClassName = L"InfiniteDesktopTestOverview";
    RegisterClassW(&c);
    app.ov = CreateWindowExW(WS_EX_TOOLWINDOW, L"InfiniteDesktopTestOverview", L"", WS_POPUP, 0, 0, 2000, 1200,
                             nullptr, nullptr, c.hInstance, nullptr);   // скрытое: нужны только сообщения
    HWND target = MakeTestWindow(L"drag me", false);
    HWND behind = MakeTestWindow(L"behind", false);
    app.wins.push_back(FakeWin(target, { 1000, 1000, 2000, 1800 }));
    app.wins.push_back(FakeWin(behind, { 1000, 1000, 2000, 1800 }));
    app.ovZ = {target,behind};
    app.overview = true;
    app.zoom = app.zoomTarget = 0.37;       // «неудобный» масштаб: 1 px курсора = 2,7 px мира
    app.axCX = app.axCY = 0; app.axWX = app.axWY = 0;   // клиент = мир * масштаб
    auto at = [](int x, int y) { return MAKELPARAM(x, y); };

    // Медленное перетаскивание шагами по 1 px: окно под курсором в (500,500).
    SendMessageW(app.ov, WM_LBUTTONDOWN, MK_LBUTTON, at(500, 500));
    CHECK(app.ovDragHwnd == target);
    for (int i = 1; i <= 120; ++i) SendMessageW(app.ov, WM_MOUSEMOVE, MK_LBUTTON, at(500 + i, 500 + i / 2));
    CHECK(app.ovDragMoved);                 // раньше медленное перетаскивание не начиналось
    // Точка захвата осталась под курсором: сдвиг мира = сдвиг курсора / масштаб, без накопленной ошибки.
    CHECK(app.wins[0].world.left == 1000 + llround(120 / 0.37));
    CHECK(app.wins[0].world.top  == 1000 + llround(60 / 0.37));
    CHECK(app.wins[0].world.right - app.wins[0].world.left == 1000);   // размер не меняется
    // Туда и обратно — ровно в исходную точку (раньше остатки округления копились).
    for (int i = 120; i >= 0; --i) SendMessageW(app.ov, WM_MOUSEMOVE, MK_LBUTTON, at(500 + i, 500 + i / 2));
    CHECK(app.wins[0].world.left == 1000 && app.wins[0].world.top == 1000);
    app.ovLastZoom = 0.37;
    SendMessageW(app.ov, WM_MOUSEMOVE, MK_LBUTTON, at(540, 500));
    SendMessageW(app.ov, WM_LBUTTONUP, 0, at(540, 500));
    CHECK(app.ovDragHwnd == nullptr);
    CHECK(app.ovLastZoom == -1);            // после отпускания кадр перерисуется с последним движением
    CHECK(app.wins[0].world.left == 1000 + llround(40 / 0.37));

    // Дрожание в пределах порога — это клик, а не перетаскивание: окно не двигается.
    RECT before = app.wins[0].world;
    CHECK(app.wins[1].world.left == 1000 && app.wins[1].world.top == 1000);
    app.ovZ = {target};
    app.wins.pop_back();
    DestroyWindow(behind);
    // Ctrl+Alt+0 начинает ту же анимацию, что и клик по пустому центру обзора.
    app.vsW = 1920; app.vsH = 1080;
    app.barP = 0.75;
    const double centerX = OvWorldX(app, 960), centerY = OvWorldY(app, 540);
    SendMessageW(app.ov, WM_LBUTTONDOWN, MK_LBUTTON, at(960, 540));
    CHECK(app.ovDragHwnd == nullptr);
    SendMessageW(app.ov, WM_LBUTTONUP, 0, at(960, 540));
    const double clickZoom = app.zoom, clickTarget = app.zoomTarget, clickBar = app.barP;
    CHECK(clickZoom == 0.37 && clickTarget == 1 && clickBar == 0.75);
    app.axCX = app.axCY = app.axWX = app.axWY = 0;
    app.zoomTarget = app.zoom;
    app.ovLastZoom = app.zoom;
    HudProc(nullptr, WM_HOTKEY, HK_ZOOM_RESET, 0);
    CHECK(app.zoom == clickZoom && app.zoomTarget == clickTarget && app.barP == clickBar);
    CHECK(std::abs(OvWorldX(app, 960) - centerX) < 1e-6 && std::abs(OvWorldY(app, 540) - centerY) < 1e-6);
    // Повторное нажатие в середине перехода сохраняет текущий кадр.
    app.zoom = 0.68; app.barP = 0.35;
    HudProc(nullptr, WM_HOTKEY, HK_ZOOM_RESET, 0);
    CHECK(app.zoom == 0.68 && app.zoomTarget == 1 && app.barP == 0.35);
    CHECK(std::abs(OvWorldX(app, 960) - centerX) < 1e-6 && std::abs(OvWorldY(app, 540) - centerY) < 1e-6);
    // ПКМ и Alt+ЛКМ задают плавный перелёт, не сдвигая первый кадр.
    app.nav.rightZoom = true;
    app.zoomTarget = app.zoom;
    const double px = OvClientX(app, before.left + 200), py = OvClientY(app, before.top + 200);
    SendMessageW(app.ov, WM_RBUTTONUP, 0, at((int)px, (int)py));
    CHECK(app.zoom == 0.68 && app.zoomTarget == 1 && app.barP == 0.35);
    CHECK(fabs(OvClientX(app, before.left + 200) - px) < 1e-6);
    CHECK(fabs(OvClientY(app, before.top + 200) - py) < 1e-6);
    CHECK(fabs(app.axWX - app.axCX - app.vsX - app.targetX) < 1e-6);
    CHECK(fabs(app.axWY - app.axCY - app.vsY - app.targetY) < 1e-6);
    app.nav.rightZoom = false;
    app.zoomTarget = app.zoom;
    BYTE originalKeys[256] = {}, keys[256] = {};
    CHECK(GetKeyboardState(originalKeys));
    CopyMemory(keys, originalKeys, sizeof(keys));
    keys[VK_MENU] = keys[VK_LMENU] = 0x80;
    CHECK(SetKeyboardState(keys));   // только очередь этого тестового потока
    SendMessageW(app.ov, WM_LBUTTONDOWN, MK_LBUTTON, at((int)px, (int)py));
    CHECK(app.ovAltClick);
    CHECK(SetKeyboardState(originalKeys));   // Alt отпустили раньше кнопки мыши
    SendMessageW(app.ov, WM_LBUTTONUP, 0, at((int)px, (int)py));
    CHECK(app.zoomTarget == 1 && app.zoom == 0.68);
    app.zoomTarget = app.zoom;
    SendMessageW(app.ov, WM_LBUTTONDOWN, MK_LBUTTON, at((int)px, (int)py));
    ReleaseCapture();
    SendMessageW(app.ov, WM_LBUTTONUP, 0, at((int)px, (int)py));
    CHECK(app.zoomTarget == app.zoom);
    app.lastActiveWindow = target;
    FocusActiveWindow(app, nullptr);
    CHECK(app.zoom == 1 && app.zoomTarget == 1 && app.barP == 0);
    CHECK(app.axWX-app.axCX-app.vsX==app.targetX && app.axWY-app.axCY-app.vsY==app.targetY);
    app.zoom=app.zoomTarget=0.37;
    app.axCX=app.axCY=app.axWX=app.axWY=0;
    DestroyWindow(target);                  // клик по закрытому окну ничего не делает — проверяем только сдвиг
    SendMessageW(app.ov, WM_LBUTTONDOWN, MK_LBUTTON, at(600, 500));
    SendMessageW(app.ov, WM_MOUSEMOVE, MK_LBUTTON, at(602, 501));
    CHECK(!app.ovDragMoved);
    SendMessageW(app.ov, WM_LBUTTONUP, 0, at(602, 501));
    CHECK(EqualRect(&before, &app.wins[0].world));

    app.wins.clear();
    DestroyWindow(app.ov);
    g_app = nullptr;
}

// ---------- Снимки интерфейса в заданном масштабе ----------
static bool SavePng(AppState& app, HWND hwnd, const std::wstring& path) {
    RECT r; GetWindowRect(hwnd, &r);
    int w = r.right - r.left, h = r.bottom - r.top;
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    HDC sdc = GetDC(nullptr);
    ScopedDC mdc(CreateCompatibleDC(sdc));
    ReleaseDC(nullptr, sdc);
    void* bits = nullptr;
    ScopedBitmap dib(CreateDIBSection(mdc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0));
    if (!mdc || !dib || !bits) return false;
    HGDIOBJ old = SelectObject(mdc, dib);
    BOOL ok = PrintWindow(hwnd, mdc, 2 /* PW_RENDERFULLCONTENT */);
    SelectObject(mdc, old);
    if (!ok || !app.wicFactory) return false;
    Microsoft::WRL::ComPtr<IWICStream> stream;
    Microsoft::WRL::ComPtr<IWICBitmapEncoder> enc;
    Microsoft::WRL::ComPtr<IWICBitmapFrameEncode> frame;
    if (FAILED(app.wicFactory->CreateStream(&stream)) ||
        FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) ||
        FAILED(app.wicFactory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) ||
        FAILED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache)) ||
        FAILED(enc->CreateNewFrame(&frame, nullptr)) || FAILED(frame->Initialize(nullptr))) return false;
    // WriteSource сам приводит формат: кодировщик PNG может выбрать не 32-битный, и запись
    // сырых 32-битных строк дала бы сдвинутую картинку.
    Microsoft::WRL::ComPtr<IWICBitmap> src;
    if (FAILED(app.wicFactory->CreateBitmapFromMemory((UINT)w, (UINT)h, GUID_WICPixelFormat32bppBGR,
                                                      (UINT)w * 4, (UINT)w * h * 4, (BYTE*)bits, &src))) return false;
    WICPixelFormatGUID fmt = GUID_WICPixelFormat24bppBGR;
    frame->SetSize((UINT)w, (UINT)h);
    frame->SetPixelFormat(&fmt);
    if (FAILED(frame->WriteSource(src.Get(), nullptr))) return false;
    return SUCCEEDED(frame->Commit()) && SUCCEEDED(enc->Commit());
}

// Интерактивная проверка DWM на собственных окнах. Измеряем только пиксели
// белой панели и её чёрной накладки, чужие окна в список перемещения не входят.
static int ProbeGlide() {
    EnableDpiAwareness();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    {
        AppState app;
        g_app = &app;
        app.hudVisible = false;
        app.vsX = 100; app.vsY = 100; app.vsW = 600; app.vsH = 300;
        InitGraphics(app);
        auto hi = GetModuleHandleW(nullptr);
        WNDCLASSW c = {};
        c.hInstance = hi; c.lpfnWndProc = OvProc; c.lpszClassName = L"IDTestGlide";
        RegisterClassW(&c);
        ScopedWindow layer(CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
            c.lpszClassName, L"", WS_POPUP, 100, 100, 600, 300, nullptr, nullptr, hi, nullptr));
        app.ov = layer;
        c.lpfnWndProc = DefWindowProcW;
        c.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
        c.lpszClassName = L"IDTestPaper";
        RegisterClassW(&c);
        ScopedWindow owner(CreateWindowExW(WS_EX_LAYERED, c.lpszClassName, L"", WS_POPUP,
            160, 160, 340, 140, nullptr, nullptr, hi, nullptr));
        SetLayeredWindowAttributes(owner, 0, 255, LWA_ALPHA);
        // SS_BLACKRECT использует системную тень, цвет зависит от темы.
        c.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
        c.lpszClassName = L"IDTestOverlay";
        RegisterClassW(&c);
        ScopedWindow panel(CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, c.lpszClassName, L"",
            WS_POPUP, 280, 190, 50, 60, owner, nullptr, hi, nullptr));
        ShowWindow(owner, SW_SHOWNOACTIVATE);
        ShowWindow(panel, SW_SHOWNOACTIVATE);
        SetWindowPos(owner, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        Pump(120);
        app.wins.push_back(FakeWin(owner, {160,160,500,300}));
        CHECK(owner && panel && layer && BeginGlide(app));
        if (app.glide) {
            CHECK(app.wins[0].glideDeferred && app.wins[0].thumbOv && !app.glideOverlays.empty());
            // В рабочем режиме слой показывает также посторонние окна. Порядок
            // их активации не должен закрывать цветовые метки теста.
            app.glideStatic.clear();
            SetWindowPos(layer, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            Pump(100);
            CHECK(WindowFromPoint({305,220}) == layer);
            for (int dx : {0, 90, -90, 0}) {
                app.camX = -dx;
                GlideFrame(app);
                Pump(45); DwmFlush(); DwmFlush();
                HDC screen = GetDC(nullptr);
                COLORREF ink = GetPixel(screen, 305 + dx, 220);
                COLORREF paper = GetPixel(screen, dx ? 305 : 395, 220);
                ReleaseDC(nullptr, screen);
                wprintf(L"offset %d, overlay %06lx, background %06lx\n", dx, ink, paper);
                CHECK(ink != CLR_INVALID && GetRValue(ink) < 32 && GetGValue(ink) < 32 && GetBValue(ink) < 32);
                CHECK(paper != CLR_INVALID && GetRValue(paper) > 220 && GetGValue(paper) > 220 && GetBValue(paper) > 220);
            }
            app.camX = -40;
            EndGlide(app);
            RECT r = {};
            CHECK(GetWindowRect(owner, &r) && r.left == 200);
            CHECK(!app.wins[0].glideDeferred && app.glideOverlays.empty());
        }
        StopGlideMover(app);
        app.wins.clear();
    }
    g_app = nullptr;
    CoUninitialize();
    return g_failed ? 1 : 0;
}

static int Shots(float scale, const std::wstring& dir) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    {
        AppState app;
        g_app = &app;
        InitLanguage();
        EnableDpiAwareness();
        UpdateVirtualScreen(app);
        InitGraphics(app);
        InitUi(app);
        app.forceScale = scale;
        HINSTANCE hi = GetModuleHandleW(nullptr);
        WNDCLASSW c = {};
        c.hInstance = hi; c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        c.lpfnWndProc = HudProc;      c.lpszClassName = L"InfiniteDesktopTestHUD";      RegisterClassW(&c);
        c.lpfnWndProc = SettingsProc; c.lpszClassName = L"InfiniteDesktopTestSettings"; RegisterClassW(&c);
        app.hud = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED,
            L"InfiniteDesktopTestHUD", L"", WS_POPUP | WS_VISIBLE, 0, 0, MAP_W, MAP_H, nullptr, nullptr, hi, nullptr);
        SetLayeredWindowAttributes(app.hud, 0, 255, LWA_ALPHA);
        PlaceHud(app);
        app.settings = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
            L"InfiniteDesktopTestSettings", Tr(S_SETTINGS_TITLE), WS_POPUP | WS_CAPTION | WS_SYSMENU,
            120, 120, SET_W, 480, nullptr, nullptr, hi, nullptr);
        InitDefaultKeys(app);
        app.keyFailed[HK_HOME] = true;                    // показать и состояние «занято»
        app.camX = app.targetX = 0; app.camY = app.targetY = 0;
        for (int i = 0; i < 4; ++i) {                     // несколько «окон» на карте
            app.wins.push_back(FakeWin(nullptr, { i * 1500 - 1800, (i % 2) * 900 - 300,
                                                  i * 1500 - 600,  (i % 2) * 900 + 500 }));
            app.wins.back().pinned = (i == 2);
        }
        app.previewsOn = false;
        RefreshHud(app);
        OpenSettings(app);
        Pump(600);
        bool a = SavePng(app, app.settings, dir + L"\\settings.png");
        bool b = SavePng(app, app.hud, dir + L"\\minimap.png");
        SendMessageW(app.settings, WM_MOUSEWHEEL, MAKEWPARAM(0, -100 * WHEEL_DELTA), 0);
        Pump(150);
        CHECK(SavePng(app, app.settings, dir + L"\\navigation.png"));
        RECT sr, hr; GetWindowRect(app.settings, &sr); GetWindowRect(app.hud, &hr);
        wprintf(L"scale %.2f: settings %dx%d (%s), minimap %dx%d (%s)\n", scale,
                (int)(sr.right - sr.left), (int)(sr.bottom - sr.top), a ? L"saved" : L"FAILED",
                (int)(hr.right - hr.left), (int)(hr.bottom - hr.top), b ? L"saved" : L"FAILED");
        app.wins.clear();
        DestroyWindow(app.settings);
        DestroyWindow(app.hud);
        g_app = nullptr;
    }
    CoUninitialize();
    return 0;
}

int DummyMain(int delayUs, int x, int y, int w, int h, int flags);   // bench.cpp
int ShadowCalib(const std::wstring& outDir);
int Bench(int count, double seconds, int slowCount, int slowUs); // bench.cpp
int BenchModes(int count, double seconds, int slowCount, int slowUs);
int BenchGlide(int count, double seconds);
int BenchReal(const std::wstring& outDir);

#ifdef INFINITE_DESKTOP_XREAL
#include "../xr/LookPan.h"
static void TestXrealWindowPan() {
    AppState app;
    EnableDpiAwareness();
    UpdateVirtualScreen(app);
    HWND h = MakeTestWindow(L"XREAL window pan", false);
    CHECK(h != nullptr);
    if (!h) return;
    const int left = app.vsX + 200, top = app.vsY + 100;
    SetWindowPos(h, nullptr, left, top, 300, 240, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    RECT before{}, after{};
    GetWindowRect(h, &before);
    app.wins.push_back(FakeWin(h, before));
    LookPan view;
    int x, y;
    view.Step(0, 0, 1000, x, y);
    view.Step(0.1, 0.05, 1000, x, y);
    app.camX += x;
    app.camY += y;
    RepositionAll(app);
    GetWindowRect(h, &after);
    CHECK(after.left == before.left - 100 && after.top == before.top + 50);
    view.Step(0, 0, 1000, x, y);
    app.camX += x;
    app.camY += y;
    RepositionAll(app);
    GetWindowRect(h, &after);
    CHECK(EqualRect(&before, &after));
    // An open settings window must not inhibit head motion.
    app.settings = MakeTestWindow(L"XREAL settings visible", true);
    CHECK(IsWindowVisible(app.settings) && !XrPanSuspended(app, false));
    POINT caption{before.left + 40, before.top + GetSystemMetrics(SM_CYCAPTION) / 2 + 5};
    XrBeginGrip(app, h, caption);
    CHECK(app.xrHeldWindow == h && !XrPanSuspended(app, true));
    app.camX = 120; app.camY = -30;
    RepositionAll(app);
    GetWindowRect(h, &after);
    CHECK(EqualRect(&before, &after));
    CHECK(app.wins[0].world.left == before.left + 120 && app.wins[0].world.top == before.top - 30);
    XrPanSuspended(app, false);
    app.camX = app.camY = 0;
    RepositionAll(app);
    GetWindowRect(h, &after);
    CHECK(after.left == before.left + 120 && after.top == before.top - 30);
    POINT client{after.left + 100, after.top + 100};
    XrBeginGrip(app, h, client);
    CHECK(XrPanSuspended(app, true));
    InitDefaultKeys(app);
    CHECK(app.keys[HK_HOME].mods == (MOD_CONTROL | MOD_ALT) && app.keys[HK_HOME].vk == 'H');
    app.camX = app.targetX = 180; app.camY = app.targetY = -95;
    app.overview = true; app.zoom = app.zoomTarget = 0.5;
    GoHome(app);
    CHECK(!app.camX && !app.camY && !app.targetX && !app.targetY);
    CHECK(app.zoom == 1 && app.zoomTarget == 1 && app.axWX-app.axCX == app.vsX &&
          app.axWY-app.axCY == app.vsY);
    DestroyWindow(app.settings);
    DestroyWindow(h);
}
int ProbeHorizon();
int ProbeStart();
#include "../src/id_xreal.h"
#include "../src/id_xreal_pointer.h"
bool GetXrealTestDisplay(RECT& monitor, RECT& work);
int SampleProjectedWindow(POINT source, COLORREF expected, float angle);
static POINT cornerDown;
static bool cornerUp;
static HWND cornerReceiver;
static HWND cornerCaption;
static LRESULT CALLBACK CornerTargetProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (m == WM_NCHITTEST && h == cornerCaption) return HTCAPTION;
    if (m == WM_LBUTTONDOWN) { cornerReceiver = h; cornerDown = {short(LOWORD(l)), short(HIWORD(l))}; return 0; }
    if (m == WM_LBUTTONUP) { cornerUp = true; return 0; }
    return DefWindowProcW(h, m, w, l);
}
#include "xr/RoomGeometry.h"
#include "../src/id_xreal_room.h"
void RoomTestPose(const RoomPose& input);

static int ProbeRoomScene() {
    EnableDpiAwareness();
    CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    RECT monitor{}, work{};
    if(!GetXrealTestDisplay(monitor,work)) {
        void UsePrimaryRoomTestMonitor();
        UsePrimaryRoomTestMonitor();
        wprintf(L"No active glasses display; checking GPU on the primary monitor.\n");
        if(!GetXrealTestDisplay(monitor,work)) return 1;
    }
    AppState app; g_app=&app; UpdateVirtualScreen(app);
    LONG cx=(monitor.left+monitor.right)/2,cy=(monitor.top+monitor.bottom)/2;
    constexpr COLORREF green=RGB(0,255,0);
    HBRUSH brush=CreateSolidBrush(green);
    WNDCLASSW cls{};cls.hInstance=GetModuleHandleW(nullptr);cls.hbrBackground=brush;
    cls.lpszClassName=L"InfiniteDesktopRoomProbe";cls.lpfnWndProc=CornerTargetProc;
    RegisterClassW(&cls);
    HWND h=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,cls.lpszClassName,L"",WS_POPUP|WS_VISIBLE,
        cx+95,cy-40,120,80,nullptr,nullptr,cls.hInstance,nullptr);
    RECT orig{};GetWindowRect(h,&orig);app.wins.push_back(FakeWin(h,orig));
    RoomPose pose{{},{0,0,0,1},1.2f,2.1f,0.5f,0.5f};
    POINT saved{};GetCursorPos(&saved);
    // Keep the pointer clear of the sampled pixels.
    SetCursorPos(cx,cy+100);
    RoomTestPose(pose);
    auto sample=[&](LONG x,LONG y,COLORREF color){return !SampleProjectedWindow({x,y},color,0);};
    bool ok=sample(cx+150,cy,green) && sample(cx+225,cy,RGB(0,0,0));
    pose.position.z=-0.5f;RoomTestPose(pose);
    ok=sample(cx+225,cy,green) && sample(cx+100,cy,RGB(0,0,0)) && ok;
    pose.position.x=0.1f;RoomTestPose(pose);
    const LONG moved=cx+LONG(std::lround(225-0.1f*pose.fx*(monitor.right-monitor.left)));
    ok=sample(moved,cy,green) && ok;
    POINT native{};HWND root=RoomPointerAt({moved,cy},nullptr,native);
    bool hit=root==h && abs(native.x-(cx+150))<=1 && abs(native.y-cy)<=1;
    HWND surface=XrealPointerLayer({moved,cy});
    cornerReceiver=nullptr;cornerUp=false;
    if(hit && surface) {
        POINT p{moved,cy};ScreenToClient(surface,&p);
        SendMessageW(surface,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(p.x,p.y));
        SendMessageW(surface,WM_LBUTTONUP,0,MAKELPARAM(p.x,p.y));Pump(40);
    }
    bool clicked=cornerReceiver==h && cornerUp && abs(cornerDown.x-55)<=1 && abs(cornerDown.y-40)<=1;
    // Anchor the selected window at a new physical point two metres in front.
    pose.position={};RoomTestPose(pose);DrawXrealRoll(0);
    AimXrealRoom();
    pose.position.x=0.25f;
    XMStoreFloat4(&pose.orientation,XMQuaternionRotationAxis(XMVectorSet(0,1,0,0),atan2f(0.25f,2.f)));
    RoomTestPose(pose);DrawXrealRoll(0);AimXrealRoom();
    pose.position={};pose.orientation={0,0,0,1};RoomTestPose(pose);
    // Avoid the reticle itself when sampling.
    bool anchored=sample(cx+12,cy+12,green) && sample(cx+150,cy,RGB(0,0,0));
    pose.position.z=0.5f;RoomTestPose(pose);
    anchored=anchored && sample(cx+31,cy+8,green) && sample(cx+48,cy+8,RGB(0,0,0));
    ok=ok && anchored;
    wprintf(L"Two-view placement and stepping back: %d\n",anchored);
    RECT after{};GetWindowRect(h,&after);
    wprintf(L"Room scene: black and projected window pixels=%d, input=%d, native rect stationary=%d\n",
        ok,hit && clicked,EqualRect(&orig,&after));
    ok=ok && hit && clicked && EqualRect(&orig,&after);
    EndXrealRoom(); CloseXrealRoll();SetCursorPos(saved.x,saved.y);
    DestroyWindow(h);UnregisterClassW(cls.lpszClassName,cls.hInstance);DeleteObject(brush);
    g_app=nullptr;CoUninitialize();return ok?0:1;
}

static int ProbeCorner() {
    EnableDpiAwareness();
    CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    AppState app; g_app=&app; UpdateVirtualScreen(app);
    COLORREF color=RGB(0,255,0);
    HBRUSH brush=CreateSolidBrush(color);
    WNDCLASSW cls{}; cls.hInstance=GetModuleHandleW(nullptr); cls.hbrBackground=brush;
    cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    cls.lpszClassName=L"InfiniteDesktopCornerTest"; cls.lpfnWndProc=CornerTargetProc;
    RegisterClassW(&cls);
    HWND h=CreateWindowExW(WS_EX_TOPMOST|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,cls.lpszClassName,L"",WS_POPUP|WS_VISIBLE,
        app.vsX+65,app.vsY+80,84,60,nullptr,nullptr,cls.hInstance,nullptr);
    RECT monitor{}, work{};
    POINT original{};
    bool ok = h && GetXrealTestDisplay(monitor,work) && GetCursorPos(&original);
    if (ok) {
        const auto center = D2D1::Point2F((monitor.left+monitor.right)*0.5f,(monitor.top+monitor.bottom)*0.5f);
        HWND anchor = CreateWindowExW(WS_EX_TOPMOST|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,
            cls.lpszClassName,L"",WS_POPUP|WS_VISIBLE,LONG(center.x)-120,LONG(center.y)-60,84,60,
            nullptr,nullptr,cls.hInstance,nullptr);
        RECT anchorRect{};
        GetWindowRect(anchor,&anchorRect);
        app.wins.push_back(FakeWin(h, {}));
        app.wins.push_back(FakeWin(anchor,anchorRect));
        for (const float angle : {-25.f,25.f}) for (const LONG y : {work.top+18,work.bottom-19})
            for (const LONG x : {work.left+18,work.right-19}) {
                const auto unrotate = D2D1::Matrix3x2F::Rotation(-angle,center);
                const auto p = unrotate.TransformPoint({float(x),float(y)});
                const POINT world{LONG(std::lround(p.x)),LONG(std::lround(p.y))};
                app.wins[0].world = {world.x-42,world.y-30,world.x+42,world.y+30};
                app.wins[0].parkedOff = false;
                SetCursorPos(LONG(center.x),LONG(center.y));
                RepositionAll(app);
                bool preview = !PtInRect(&work,world) && !SampleProjectedWindow(world,color,angle);
                RECT parked{};
                GetWindowRect(h,&parked);
                bool steady = true;
                for (int step=1;step<=12;++step) {
                    LONG px = LONG(center.x + (x-center.x)*step/12);
                    LONG py = LONG(center.y + (y-center.y)*step/12);
                    SetCursorPos(px,py);
                    Pump(12);
                    DrawXrealRoll(angle);
                    RECT observed{}, adjacent{};
                    steady &= GetWindowRect(anchor,&observed) && EqualRect(&observed,&anchorRect) &&
                        GetWindowRect(h,&adjacent) && EqualRect(&adjacent,&parked) &&
                        !app.camX && !app.camY && !app.targetX && !app.targetY;
                }
                POINT at{};
                bool hit = GetCursorPos(&at) && at.x == x && at.y == y && XrealPointerLayer(at);
                // Sample beside the cursor so the pointer shape cannot mask the target color.
                const float insideX = x < center.x ? 28.f : -28.f;
                const float insideY = y < center.y ? 12.f : -12.f;
                auto samplePoint = unrotate.TransformPoint({x+insideX,y+insideY});
                bool painted = !SampleProjectedWindow({LONG(std::lround(samplePoint.x)),LONG(std::lround(samplePoint.y))},color,angle);
                cornerDown = {-100,-100}; cornerUp = false;
                cornerReceiver = nullptr;
                GetCursorPos(&at);
                if (hit && painted && at.x==x && at.y==y && XrealPointerLayer(at)) {
                    INPUT click[2]{};
                    click[0].type=click[1].type=INPUT_MOUSE;
                    click[0].mi.dwFlags=MOUSEEVENTF_LEFTDOWN; click[1].mi.dwFlags=MOUSEEVENTF_LEFTUP;
                    SendInput(2,click,sizeof(INPUT));
                    Pump(50);
                }
                bool clicked=cornerReceiver==h && cornerUp && abs(cornerDown.x-42)<=1 && abs(cornerDown.y-30)<=1;
                wprintf(L"Corner (%ld,%ld) at %+.0f: preview=%d pointer=%d stationary=%d pixel=%d click=%d client=(%ld,%ld)\n",
                        x,y,angle,preview,hit,steady,painted,clicked,cornerDown.x,cornerDown.y);
                ok &= preview && hit && steady && painted && clicked;
            }
        // A projected caption drag should move only the grabbed window. Use the
        // overlay's normal window procedure and a separate, stationary neighbour.
        const POINT from{work.right-19, work.bottom-19};
        const POINT to{from.x-64,from.y-32};
        const auto inverse = D2D1::Matrix3x2F::Rotation(-25.f,center);
        auto a = inverse.TransformPoint({float(from.x),float(from.y)});
        auto b = inverse.TransformPoint({float(to.x),float(to.y)});
        RECT initial = app.wins[0].world;
        cornerCaption = h;
        SetCursorPos(from.x,from.y);
        Pump(20);
        HWND surface = XrealPointerLayer(from);
        if (surface && XrealPointerLayer(to) == surface) {
            POINT localFrom=from, localTo=to;
            ScreenToClient(surface,&localFrom); ScreenToClient(surface,&localTo);
            SendMessageW(surface,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(localFrom.x,localFrom.y));
            SendMessageW(surface,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(localTo.x,localTo.y));
            SendMessageW(surface,WM_LBUTTONUP,0,MAKELPARAM(localTo.x,localTo.y));
        }
        RECT actualAnchor{};
        bool moved = abs(app.wins[0].world.left-initial.left-(std::lround(b.x)-std::lround(a.x))) <= 1 &&
            abs(app.wins[0].world.top-initial.top-(std::lround(b.y)-std::lround(a.y))) <= 1;
        bool neighbor = GetWindowRect(anchor,&actualAnchor) && EqualRect(&actualAnchor,&anchorRect);
        wprintf(L"Projected caption drag: grabbed window moved=%d, neighbour stationary=%d\n", moved, neighbor);
        ok &= moved && neighbor && !app.xrProjectedMove && !app.xrHeldWindow;
        cornerCaption = nullptr;
        CloseXrealRoll();
        DestroyWindow(anchor);
        SetCursorPos(original.x,original.y);
        ok &= app.camX==0 && app.camY==0 && app.targetX==0 && app.targetY==0;
    }
    int result = ok ? 0 : 1;
    DestroyWindow(h); UnregisterClassW(cls.lpszClassName,cls.hInstance); DeleteObject(brush);
    g_app=nullptr; CoUninitialize(); return result;
}
int TestXreal();
int ProbeGlasses();
int ProbeRoomTracking();
#endif
int wmain(int argc, wchar_t** argv) {
#ifdef INFINITE_DESKTOP_XREAL
    if (argc == 2 && !lstrcmpW(argv[1], L"--room-scene-probe")) return ProbeRoomScene();
    if (argc == 2 && !lstrcmpW(argv[1], L"--room-probe")) return ProbeRoomTracking();
    if (argc == 2 && !lstrcmpW(argv[1], L"--corner-probe")) return ProbeCorner();
    if (argc == 2 && !lstrcmpW(argv[1], L"--start-probe")) return ProbeStart();
    if (argc == 2 && !lstrcmpW(argv[1], L"--horizon-probe")) return ProbeHorizon();
    if (argc == 2 && !lstrcmpW(argv[1], L"--probe")) return ProbeGlasses();
    g_failed += TestXreal();
#endif
    if (argc >= 7 && !lstrcmpW(argv[1], L"--dummy"))
        return DummyMain(_wtoi(argv[2]), _wtoi(argv[3]), _wtoi(argv[4]), _wtoi(argv[5]), _wtoi(argv[6]), argc > 7 ? _wtoi(argv[7]) : 0);
    if (argc == 3 && !lstrcmpW(argv[1], L"--shadow-calib")) return ShadowCalib(argv[2]);
    if (argc >= 2 && !lstrcmpW(argv[1], L"--bench-real")) return BenchReal(argc > 2 ? argv[2] : L"");
    if (argc >= 2 && !lstrcmpW(argv[1], L"--bench-glide"))   // плавная панорама при разной доле рабочего потока
        return BenchGlide(argc > 2 ? _wtoi(argv[2]) : 24, argc > 3 ? _wtof(argv[3]) : 2.5);
    if (argc >= 2 && !lstrcmpW(argv[1], L"--bench-modes"))   // сравнение способов перемещения окон
        return BenchModes(argc > 2 ? _wtoi(argv[2]) : 12, argc > 3 ? _wtof(argv[3]) : 3.0,
                          argc > 4 ? _wtoi(argv[4]) : 0, argc > 5 ? _wtoi(argv[5]) : 0);
    if (argc >= 2 && !lstrcmpW(argv[1], L"--bench"))   // --bench [windows] [seconds] [slow windows] [slow microseconds]
        return Bench(argc > 2 ? _wtoi(argv[2]) : 12, argc > 3 ? _wtof(argv[3]) : 4.0,
                     argc > 4 ? _wtoi(argv[4]) : 0, argc > 5 ? _wtoi(argv[5]) : 0);
    if (argc == 2 && !lstrcmpW(argv[1], L"--glide-probe")) return ProbeGlide();
    if (argc == 4 && !lstrcmpW(argv[1], L"--shot")) return Shots((float)_wtof(argv[2]), argv[3]);
    UseTempConfigDir();
#ifdef INFINITE_DESKTOP_XREAL
    TestXrealWindowPan();
#endif
    TestParkPosition();
    TestPickFocusTarget();
    TestMatchSavedLayout();
    TestLayoutFile();
    TestHotkeysFile();
    TestMarksFile();
    TestSessionFile();
    TestWheelInput();
    TestNavigation();
    TestEdges();
    TestGlideSurfaces();
    TestOverviewDrag();
    TestShadowBitmap();
    TestWindowKeepsPlace();
    RemoveTempConfigDir();
    wprintf(L"\n%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
