#include "xr/XrealHid.h"

#include <setupapi.h>
#include <hidsdi.h>
#include <hidpi.h>

// ── Поиск интерфейса: путь HID содержит «vid_XXXX&pid_XXXX&mi_XX» ──────────────
static std::vector<std::wstring> EnumHidPaths() {
    std::vector<std::wstring> out;
    GUID guid; HidD_GetHidGuid(&guid);
    HDEVINFO set = SetupDiGetClassDevsW(&guid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return out;
    SP_DEVICE_INTERFACE_DATA ifd{ sizeof(ifd) };
    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(set, nullptr, &guid, i, &ifd); ++i) {
        DWORD need = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &ifd, nullptr, 0, &need, nullptr);
        if (!need) continue;
        std::vector<uint8_t> mem(need);
        auto* det = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(mem.data());
        det->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (SetupDiGetDeviceInterfaceDetailW(set, &ifd, det, need, nullptr, nullptr)) out.emplace_back(det->DevicePath);
    }
    SetupDiDestroyDeviceInfoList(set);
    return out;
}

bool XrealHid::Open(uint16_t vid, uint16_t pid, int iface) {
    Close();
    wchar_t tag[64];
    swprintf_s(tag, L"vid_%04x&pid_%04x&mi_%02x", vid, pid, iface);
    for (auto& path : EnumHidPaths()) {
        std::wstring low = path;
        for (auto& c : low) c = (wchar_t)towlower(c);
        if (low.find(tag) == std::wstring::npos) continue;
        HANDLE h = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                               OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        if (h == INVALID_HANDLE_VALUE) { LOGW("[xreal] не открыть %ls: ошибка %lu", tag, GetLastError()); return false; }
        PHIDP_PREPARSED_DATA pp = nullptr;
        HIDP_CAPS caps{};
        if (HidD_GetPreparsedData(h, &pp)) { HidP_GetCaps(pp, &caps); HidD_FreePreparsedData(pp); }
        m_h = h;
        m_inLen = caps.InputReportByteLength;
        m_outLen = caps.OutputReportByteLength;
        m_readEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        m_writeEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        m_buf.assign(std::max<size_t>(m_inLen, 65), 0);
        return true;
    }
    return false;
}

void XrealHid::Close() {
    if (m_h != INVALID_HANDLE_VALUE) {
        if (m_pending) { CancelIoEx(m_h, &m_readOv); DWORD n; GetOverlappedResult(m_h, &m_readOv, &n, TRUE); m_pending = false; }
        CloseHandle(m_h);
        m_h = INVALID_HANDLE_VALUE;
    }
    if (m_readEvent) { CloseHandle(m_readEvent); m_readEvent = nullptr; }
    if (m_writeEvent) { CloseHandle(m_writeEvent); m_writeEvent = nullptr; }
}

bool XrealHid::Write(const uint8_t* payload, size_t n) {
    if (!IsOpen()) return false;
    std::vector<uint8_t> rep(std::max<size_t>(m_outLen, n + 1), 0);
    memcpy(rep.data() + 1, payload, n);   // байт 0 — Report ID (0)
    OVERLAPPED ov{}; ov.hEvent = m_writeEvent; ResetEvent(m_writeEvent);
    DWORD done = 0;
    if (!WriteFile(m_h, rep.data(), (DWORD)rep.size(), &done, &ov)) {
        if (GetLastError() != ERROR_IO_PENDING) return false;
        if (WaitForSingleObject(m_writeEvent, 1000) != WAIT_OBJECT_0) { CancelIoEx(m_h, &ov); GetOverlappedResult(m_h, &ov, &done, TRUE); return false; }
        if (!GetOverlappedResult(m_h, &ov, &done, FALSE)) return false;
    }
    return true;
}

int XrealHid::Read(uint8_t* out, size_t cap, uint32_t timeoutMs) {
    if (!IsOpen()) return -1;
    if (!m_pending) {
        m_readOv = {}; m_readOv.hEvent = m_readEvent; ResetEvent(m_readEvent);
        DWORD n = 0;
        if (ReadFile(m_h, m_buf.data(), (DWORD)m_buf.size(), &n, &m_readOv)) {
            int len = std::max(0, (int)n - 1);
            len = std::min(len, (int)cap);
            memcpy(out, m_buf.data() + 1, len);
            return len;
        }
        if (GetLastError() != ERROR_IO_PENDING) return -1;
        m_pending = true;
    }
    DWORD w = WaitForSingleObject(m_readEvent, timeoutMs);
    if (w == WAIT_TIMEOUT) return 0;   // запрос остаётся висеть до следующего вызова
    m_pending = false;
    DWORD n = 0;
    if (!GetOverlappedResult(m_h, &m_readOv, &n, FALSE)) return -1;
    int len = std::min(std::max(0, (int)n - 1), (int)cap);
    memcpy(out, m_buf.data() + 1, len);   // без Report ID
    return len;
}

// ── CRC32 (стандартный, poly 0xEDB88320) ──────────────────────────────────────
uint32_t XrealCrc32(const uint8_t* p, size_t n) {
    static uint32_t tbl[256];
    static bool init = false;
    if (!init) {
        for (uint32_t i = 0; i < 256; ++i) { uint32_t c = i; for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1; tbl[i] = c; }
        init = true;
    }
    uint32_t r = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; ++i) r = (r >> 8) ^ tbl[(p[i] ^ r) & 0xFF];
    return r ^ 0xFFFFFFFFu;
}

template <class T> static void Put(uint8_t* p, T v) { memcpy(p, &v, sizeof(T)); }
template <class T> static T Get(const uint8_t* p) { T v; memcpy(&v, p, sizeof(T)); return v; }

std::optional<std::vector<uint8_t>> XrealMcuCommand(XrealHid& d, uint16_t cmd, const std::vector<uint8_t>& data) {
    uint8_t p[64]{};
    p[0] = 0xFD;
    uint16_t len = (uint16_t)(data.size() + 17);
    Put<uint16_t>(p + 5, len);
    Put<uint32_t>(p + 7, 0x1337u);
    Put<uint16_t>(p + 15, cmd);
    if (!data.empty()) memcpy(p + 22, data.data(), std::min<size_t>(data.size(), 42));
    Put<uint32_t>(p + 1, XrealCrc32(p + 5, len));
    if (!d.Write(p, sizeof(p))) return std::nullopt;
    uint8_t r[1024];
    for (int i = 0; i < 64; ++i) {
        int n = d.Read(r, sizeof(r), 1500);
        if (n <= 0) return std::nullopt;
        if (n < 22 || r[0] != 0xFD || Get<uint16_t>(r + 15) != cmd) continue;
        int dl = std::max(0, (int)Get<uint16_t>(r + 5) - 17);
        dl = std::min(dl, n - 22);
        return std::vector<uint8_t>(r + 22, r + 22 + dl);
    }
    return std::nullopt;
}

std::optional<std::vector<uint8_t>> XrealImuCommand(XrealHid& d, uint8_t cmd, const std::vector<uint8_t>& data,
                                                    const std::function<void(const uint8_t*, int)>& onOther) {
    uint8_t p[64]{};
    p[0] = 0xAA;
    uint16_t len = (uint16_t)(data.size() + 3);
    Put<uint16_t>(p + 5, len);
    p[7] = cmd;
    if (!data.empty()) memcpy(p + 8, data.data(), std::min<size_t>(data.size(), 56));
    Put<uint32_t>(p + 1, XrealCrc32(p + 5, len));
    if (!d.Write(p, sizeof(p))) return std::nullopt;
    std::vector<uint8_t> r(1024);
    for (int i = 0; i < 256; ++i) {
        int n = d.Read(r.data(), r.size(), 300);
        if (n <= 0) return std::nullopt;
        if (n >= 8 && r[0] == 0xAA && r[7] == cmd) {
            int dl = std::min(std::max(0, (int)Get<uint16_t>(r.data() + 5) - 3), n - 8);
            return std::vector<uint8_t>(r.begin() + 8, r.begin() + 8 + dl);
        }
        if (onOther) onOther(r.data(), n);
    }
    return std::nullopt;
}
