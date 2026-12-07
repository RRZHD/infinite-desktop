#include "xr/XrealCamUsb.h"

#include <setupapi.h>
#include <objbase.h>
#include <cfgmgr32.h>
#include <winusb.h>
#pragma comment(lib,"winusb.lib")
#pragma comment(lib,"cfgmgr32.lib")
#include <condition_variable>
#include <chrono>

// ── Раскладка кадра ─────────────────────────────────────────────────────────────
static constexpr uint32_t kRawW = 640, kRawH = 480;          // сенсор (как передаётся)
static constexpr size_t kImgBytes = kRawW * kRawH;           // 307200
static constexpr size_t kFrameBytes = 640 * 482;             // 308480 = YUY2 640×241
static constexpr size_t kChunk = 2400, kChunks = 128;
static const uint8_t kChunkMap[kChunks] = {
    119, 54, 21, 0, 108, 22, 51, 63, 93, 99, 67, 7, 32, 112, 52, 43,
    14, 35, 75, 116, 64, 71, 44, 89, 18, 88, 26, 61, 70, 56, 90, 79,
    87, 120, 81, 101, 121, 17, 72, 31, 53, 124, 127, 113, 111, 36, 48,
    19, 37, 83, 126, 74, 109, 5, 84, 41, 76, 30, 110, 29, 12, 115, 28,
    102, 105, 62, 103, 20, 3, 68, 49, 77, 117, 125, 106, 60, 69, 98, 9,
    16, 78, 47, 40, 2, 118, 34, 13, 50, 46, 80, 85, 66, 42, 123, 122,
    96, 11, 25, 97, 39, 6, 86, 1, 8, 82, 92, 59, 104, 24, 15, 73, 65,
    38, 58, 10, 23, 33, 55, 57, 107, 100, 94, 27, 95, 45, 91, 4, 114 };

template <class T> static T Get(const uint8_t* p) { T v; memcpy(&v, p, sizeof(T)); return v; }

bool XrealCamUsb::DecodeRaw(const uint8_t* raw, size_t n, std::vector<uint8_t>& out, bool& right, uint64_t& tsNs, uint64_t& pairUs, int32_t& seq) {
    if (n < kFrameBytes) return false;
    const uint8_t* meta = raw + kImgBytes;
    tsNs = Get<uint64_t>(meta + 0);        // нс, своя у каждой камеры
    seq = Get<int16_t>(meta + 18);
    right = meta[0x3B] != 0;
    pairUs = Get<uint64_t>(meta + 0x3E);   // мкс, общая у пары
    // Начальный кусок: у него минимальная сумма первых 128 байт (служебная полоса кадра).
    int minIdx = 0; uint32_t minSum = UINT32_MAX;
    for (size_t c = 0; c < kChunks; ++c) {
        uint32_t s = 0; const uint8_t* p = raw + c * kChunk;
        for (int i = 0; i < 128; ++i) s += p[i];
        if (s < minSum) { minSum = s; minIdx = (int)c; }
    }
    int mapIdx = 0;
    for (int i = 0; i < (int)kChunks; ++i) if (kChunkMap[i] == minIdx) { mapIdx = i; break; }
    // Сборка сенсорного кадра 640×480 (строки по 640).
    static thread_local std::vector<uint8_t> sensor(kImgBytes);
    for (size_t t = 0; t < kChunks; ++t) {
        memcpy(sensor.data() + t * kChunk, raw + (size_t)kChunkMap[mapIdx] * kChunk, kChunk);
        mapIdx = (mapIdx + 1) % (int)kChunks;
    }
    // Портрет 480×640 — поворот на 90°: out(x, y) = sensor(row = W−1−x, col = y). Простое
    // транспонирование («rotation=2» у xreal-vio-vr) даёт зеркальный кадр — с заводской
    // калибровкой он не сходится (эпиполярная ошибка ~2,5° против 0,05°). Левая камера
    // стоит перевёрнутой — ещё поворот на 180°.
    out.resize((size_t)StereoFrame::W * StereoFrame::H);
    for (uint32_t y = 0; y < StereoFrame::H; ++y) {
        uint8_t* dst = out.data() + (size_t)y * StereoFrame::W;
        for (uint32_t x = 0; x < StereoFrame::W; ++x) {
            uint32_t sx = StereoFrame::W - 1 - x, sy = y;
            if (!right) { sx = x; sy = StereoFrame::H - 1 - y; }
            dst[x] = sensor[(size_t)sx * kRawW + sy];
        }
    }
    return true;
}

// ── Поиск интерфейса WinUSB: GUID из реестра устройства (Device Parameters) ─────
std::wstring XrealCamUsb::FindWinUsbPath() {
    HDEVINFO set = SetupDiGetClassDevsW(nullptr, L"USB", nullptr, DIGCF_PRESENT | DIGCF_ALLCLASSES);
    if (set == INVALID_HANDLE_VALUE) return {};
    std::wstring guidStr;
    SP_DEVINFO_DATA dev{ sizeof(dev) };
    for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &dev); ++i) {
        wchar_t id[512];
        if (CM_Get_Device_IDW(dev.DevInst, id, 512, 0) != CR_SUCCESS) continue;
        std::wstring s = id; for (auto& c : s) c = (wchar_t)towupper(c);
        if (s.find(L"VID_3318&PID_0426&MI_03") == std::wstring::npos) continue;
        HKEY k = SetupDiOpenDevRegKey(set, &dev, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
        if (k == INVALID_HANDLE_VALUE) continue;
        wchar_t buf[512]; DWORD sz = sizeof(buf), type = 0;
        if (RegQueryValueExW(k, L"DeviceInterfaceGUIDs", nullptr, &type, (BYTE*)buf, &sz) == ERROR_SUCCESS) guidStr = buf;   // REG_MULTI_SZ — первый
        else { sz = sizeof(buf); if (RegQueryValueExW(k, L"DeviceInterfaceGUID", nullptr, &type, (BYTE*)buf, &sz) == ERROR_SUCCESS) guidStr = buf; }
        RegCloseKey(k);
        break;
    }
    SetupDiDestroyDeviceInfoList(set);
    if (guidStr.empty()) return {};
    GUID g;
    if (CLSIDFromString(guidStr.c_str(), &g) != S_OK) return {};
    HDEVINFO is = SetupDiGetClassDevsW(&g, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (is == INVALID_HANDLE_VALUE) return {};
    std::wstring path;
    SP_DEVICE_INTERFACE_DATA ifd{ sizeof(ifd) };
    if (SetupDiEnumDeviceInterfaces(is, nullptr, &g, 0, &ifd)) {
        DWORD need = 0;
        SetupDiGetDeviceInterfaceDetailW(is, &ifd, nullptr, 0, &need, nullptr);
        std::vector<uint8_t> mem(need);
        auto* det = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(mem.data());
        det->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (SetupDiGetDeviceInterfaceDetailW(is, &ifd, det, need, nullptr, nullptr)) path = det->DevicePath;
    }
    SetupDiDestroyDeviceInfoList(is);
    return path;
}

// ── UVC поверх WinUSB ──────────────────────────────────────────────────────────
namespace {
struct UvcDevice {
    HANDLE file = INVALID_HANDLE_VALUE;
    WINUSB_INTERFACE_HANDLE vc = nullptr, vs = nullptr;
    uint8_t vsIface = 4, ep = 0x84;
    uint32_t maxPayload = 0;

    bool Open(const std::wstring& path) {
        file = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED, nullptr);
        if (file == INVALID_HANDLE_VALUE) { LOGW("[camusb] не открыть: %lu", GetLastError()); return false; }
        if (!WinUsb_Initialize(file, &vc)) { LOGW("[camusb] WinUsb_Initialize: %lu", GetLastError()); return false; }
        if (!WinUsb_GetAssociatedInterface(vc, 0, &vs)) { LOGW("[camusb] нет интерфейса потока: %lu", GetLastError()); return false; }
        USB_INTERFACE_DESCRIPTOR id{};
        if (WinUsb_QueryInterfaceSettings(vs, 0, &id)) vsIface = id.bInterfaceNumber;
        LOGI("[camusb] интерфейс потока %u, конечных точек %u", vsIface, id.bNumEndpoints);
        for (UCHAR i = 0; i < id.bNumEndpoints; ++i) {
            WINUSB_PIPE_INFORMATION pi{};
            if (WinUsb_QueryPipe(vs, 0, i, &pi) && pi.PipeType == UsbdPipeTypeBulk && (pi.PipeId & 0x80)) ep = pi.PipeId;
        }
        return true;
    }
    void Close() {
        if (vs) { WinUsb_AbortPipe(vs, ep); WinUsb_Free(vs); vs = nullptr; }
        if (vc) { WinUsb_Free(vc); vc = nullptr; }
        if (file != INVALID_HANDLE_VALUE) { CloseHandle(file); file = INVALID_HANDLE_VALUE; }
    }
    // Запрос класса UVC к интерфейсу потока: SET_CUR 0x01, GET_CUR 0x81; селектор PROBE 1 / COMMIT 2.
    bool Ctrl(bool set, uint8_t req, uint8_t selector, uint8_t* data, uint16_t len, ULONG* got = nullptr) {
        WINUSB_SETUP_PACKET sp{};
        sp.RequestType = set ? 0x21 : 0xA1;
        sp.Request = req;
        sp.Value = (USHORT)(selector << 8);
        sp.Index = vsIface;
        sp.Length = len;
        ULONG n = 0;
        // Запрос к интерфейсу — через его собственный дескриптор WinUSB (поток — vs).
        BOOL ok = WinUsb_ControlTransfer(vs, sp, data, len, &n, nullptr);
        if (got) *got = n;
        return ok != FALSE;
    }
    bool Negotiate() {
        uint8_t p[48]{};
        ULONG got = 0;
        // Текущие параметры (длина структуры зависит от версии UVC: 26 / 34 / 48).
        if (!Ctrl(false, 0x81, 1, p, 48, &got) || got < 26) { LOGW("[camusb] PROBE GET_CUR: %lu (%lu байт)", GetLastError(), got); got = 26; }
        uint16_t len = (uint16_t)got;
        memset(p, 0, sizeof(p));
        p[0] = 1;                                   // bmHint: интервал кадра фиксирован
        p[2] = 1; p[3] = 1;                         // формат 1, кадр 1 (640×241)
        uint32_t interval = 166667; memcpy(p + 4, &interval, 4);   // 60 к/с
        if (!Ctrl(true, 0x01, 1, p, len)) { LOGW("[camusb] PROBE SET_CUR: %lu", GetLastError()); return false; }
        if (!Ctrl(false, 0x81, 1, p, len, &got)) { LOGW("[camusb] PROBE GET_CUR: %lu", GetLastError()); return false; }
        maxPayload = Get<uint32_t>(p + 22);
        uint32_t maxFrame = Get<uint32_t>(p + 18);
        LOGI("[camusb] согласовано: формат %u кадр %u интервал %u, кадр %u байт, передача %u байт (структура %u байт)",
             p[2], p[3], Get<uint32_t>(p + 4), maxFrame, maxPayload, len);
        if (!Ctrl(true, 0x01, 2, p, len)) { LOGW("[camusb] COMMIT SET_CUR: %lu", GetLastError()); return false; }
        UCHAR raw = 1;
        WinUsb_SetPipePolicy(vs, ep, RAW_IO, 1, &raw);
        ULONG to = 1000;
        WinUsb_SetPipePolicy(vs, ep, PIPE_TRANSFER_TIMEOUT, sizeof(to), &to);
        WinUsb_ResetPipe(vs, ep);
        return true;
    }
};

// Сборщик кадров из передач UVC (заголовок: длина, флаги — FID бит 0, EOF бит 1, ERR бит 6).
struct Assembler {
    std::vector<uint8_t> frame;
    int fid = -1;
    std::function<void(const std::vector<uint8_t>&)> onFrame;
    void Push(const uint8_t* p, size_t n) {
        if (n < 2) return;
        uint8_t hl = p[0], fl = p[1];
        if (hl < 2 || hl > n) { frame.clear(); return; }
        int f = fl & 1;
        if (fid >= 0 && f != fid && !frame.empty()) Finish();   // смена FID — начался новый кадр
        fid = f;
        if (fl & 0x40) { frame.clear(); return; }               // ошибка потока
        frame.insert(frame.end(), p + hl, p + n);
        if (fl & 0x02) Finish();                                 // EOF
    }
    void Finish() {
        if (frame.size() >= kFrameBytes && onFrame) onFrame(frame);
        frame.clear();
    }
};
} // namespace

bool XrealCamUsb::Start(std::function<void(const StereoFrame&)> onFrame) {
    Stop();
    m_onFrame = std::move(onFrame);
    m_run = true;
    m_thread = std::thread([this] { ThreadMain(); });
    return true;
}

void XrealCamUsb::Stop() {
    m_run = false;
    if (m_thread.joinable()) m_thread.join();
}

void XrealCamUsb::ThreadMain() {
    SetThreadDescription(GetCurrentThread(), L"xreal-camusb");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    std::wstring path = FindWinUsbPath();
    if (path.empty()) { LOGW("[camusb] интерфейс камер с драйвером WinUSB не найден (поставьте WinUSB на MI_03 Zadig'ом)"); m_run = false; return; }
    UvcDevice d;
    if (!d.Open(path) || !d.Negotiate()) { d.Close(); m_run = false; return; }
    const uint32_t xfer = d.maxPayload >= 512 ? std::min<uint32_t>(d.maxPayload, 1u << 20) : 16384;
    constexpr int kQueue = 8;
    struct Req { OVERLAPPED ov{}; std::vector<uint8_t> buf; };
    std::vector<Req> reqs(kQueue);
    auto submit = [&](Req& r) {
        ResetEvent(r.ov.hEvent);
        if (!WinUsb_ReadPipe(d.vs, d.ep, r.buf.data(), (ULONG)r.buf.size(), nullptr, &r.ov) && GetLastError() != ERROR_IO_PENDING) return false;
        return true;
    };
    for (auto& r : reqs) { r.buf.resize(xfer); r.ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr); submit(r); }

    // Стереопара — по меткам экспозиции, а не по номеру кадра: снимки камер с одним
    // номером отстоят на период (33 мс), одновременны правый кадр n и левый n+1 (Δ ~16 мкс).
    StereoFrame last[2]; bool have[2] = { false, false };
    Assembler as;
    as.onFrame = [&](const std::vector<uint8_t>& raw) {
        std::vector<uint8_t> img; bool right = false; uint64_t ts = 0, pus = 0; int32_t seq = 0;
        if (!DecodeRaw(raw.data(), raw.size(), img, right, ts, pus, seq)) return;
        int e = right ? 1 : 0, o = 1 - e;
        last[e].img[e] = std::move(img); last[e].tsNs[e] = ts; last[e].pairTsUs = pus; last[e].seq = seq;
        have[e] = true;
        if (have[o] && std::llabs((long long)last[o].tsNs[o] - (long long)ts) < 5'000'000) {
            StereoFrame pair;
            pair.img[e] = std::move(last[e].img[e]); pair.tsNs[e] = ts;
            pair.img[o] = std::move(last[o].img[o]); pair.tsNs[o] = last[o].tsNs[o];
            pair.pairTsUs = pus; pair.seq = seq;
            have[0] = have[1] = false;
            ++m_frames;
            if (m_onFrame) m_onFrame(pair);
        }
    };
    int idx = 0, errors = 0;
    while (m_run) {
        Req& r = reqs[idx];
        DWORD w = WaitForSingleObject(r.ov.hEvent, 500);
        if (w == WAIT_TIMEOUT) { continue; }
        ULONG n = 0;
        if (!WinUsb_GetOverlappedResult(d.vs, &r.ov, &n, FALSE)) {
            if (++errors > 20) { LOGW("[camusb] чтение: %lu — поток прерван", GetLastError()); break; }
        } else {
            errors = 0;
            as.Push(r.buf.data(), n);
        }
        submit(r);
        idx = (idx + 1) % kQueue;
    }
    WinUsb_AbortPipe(d.vs, d.ep);
    for (auto& r : reqs) { ULONG n; WinUsb_GetOverlappedResult(d.vs, &r.ov, &n, TRUE); CloseHandle(r.ov.hEvent); }
    // COMMIT с нулями не нужен: закрытие интерфейса останавливает поток.
    d.Close();
    m_run = false;
}
