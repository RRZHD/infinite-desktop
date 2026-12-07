#include "xr/XrealGlasses.h"

template <class T> static T Get(const uint8_t* p) { T v; memcpy(&v, p, sizeof(T)); return v; }
static int I24(const uint8_t* b) { int v = b[0] | b[1] << 8 | b[2] << 16; return (v << 8) >> 8; }

// IMU-команды (ar-drivers-rs, nreal_air.rs).
static constexpr uint8_t kImuStream = 0x19;          // [1] — включить поток, [0] — выключить
// MCU-команды.
static constexpr uint16_t kMcuGetMode = 0x07;

bool XrealGlasses::Present() {
    XrealHid h;
    return h.Open(kVid, kPidAir2Ultra, kMcuIface);
}

int XrealGlasses::GetDisplayMode() {
    XrealHid mcu;
    if (!mcu.Open(kVid, kPidAir2Ultra, kMcuIface)) return -1;
    auto r = XrealMcuCommand(mcu, kMcuGetMode, {});
    return (r && r->size() > 1) ? (*r)[1] : -1;
}

std::string XrealGlasses::ReadCalibration() {
    // Читается до включения потока: ответы на команды ищутся среди пакетов IMU.
    XrealHid imu;
    if (!imu.Open(kVid, kPidAir2Ultra, kImuIface)) return {};
    XrealImuCommand(imu, kImuStream, { 0 });
    auto lenR = XrealImuCommand(imu, 0x14, {});
    if (!lenR || lenR->size() < 4) { LOGW("[xreal] калибровка: нет длины"); return {}; }
    uint32_t len = Get<uint32_t>(lenR->data());
    if (len == 0 || len > (4u << 20)) { LOGW("[xreal] калибровка: странная длина %u", len); return {}; }
    std::string out;
    out.reserve(len);
    while (out.size() < len) {
        auto seg = XrealImuCommand(imu, 0x15, {});
        if (!seg || seg->empty()) { LOGW("[xreal] калибровка: оборвалась на %zu из %u байт", out.size(), len); return {}; }
        out.append(reinterpret_cast<const char*>(seg->data()), seg->size());
    }
    out.resize(len);
    LOGI("[xreal] калибровка из очков: %u байт", len);
    return out;
}

bool XrealGlasses::ParseImu(const uint8_t* p, int n, ImuSample& s) {
    if (n < 42 || p[0] != 1 || p[1] != 2) return false;
    int o = 4;
    uint64_t ts = Get<uint64_t>(p + o) / 1000; o += 8;
    float gm = (float)Get<uint16_t>(p + o); o += 2; float gd = (float)Get<uint32_t>(p + o); o += 4;
    float gx = (float)I24(p + o), gy = (float)I24(p + o + 3), gz = (float)I24(p + o + 6); o += 9;
    float am = (float)Get<uint16_t>(p + o); o += 2; float ad = (float)Get<uint32_t>(p + o); o += 4;
    float ax = (float)I24(p + o), ay = (float)I24(p + o + 3), az = (float)I24(p + o + 6);
    if (gd == 0 || ad == 0) return false;
    constexpr float D2R = XM_PI / 180.0f, G = 9.81f;
    s.tUs = ts;
    s.gyro = { -(gx * gm / gd) * D2R, (gz * gm / gd) * D2R, (gy * gm / gd) * D2R };
    s.acc = { -(ax * am / ad) * G, (az * am / ad) * G, (ay * am / ad) * G };
    return true;
}

bool XrealGlasses::OpenImu() {
    if (!m_imu.Open(kVid, kPidAir2Ultra, kImuIface)) return false;
    XrealImuCommand(m_imu, kImuStream, { 1 });
    return true;
}

bool XrealGlasses::Start(std::function<void(const ImuSample&)> onSample) {
    Stop();
    m_onSample = std::move(onSample);
    m_run = true;
    m_thread = std::thread([this] { ThreadMain(); });
    return true;
}

void XrealGlasses::Stop() {
    m_run = false;
    if (m_thread.joinable()) m_thread.join();
    if (m_imu.IsOpen()) { XrealImuCommand(m_imu, kImuStream, { 0 }); m_imu.Close(); }
    m_streaming = false;
}

void XrealGlasses::ThreadMain() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    SetThreadDescription(GetCurrentThread(), L"xreal-imu");
    std::vector<uint8_t> buf(1024);
    int silentMs = 0;
    while (m_run) {
        if (!m_imu.IsOpen()) {
            m_streaming = false;
            if (!OpenImu()) { Sleep(500); continue; }
            LOGI("[xreal] поток IMU открыт");
            silentMs = 0;
        }
        int n = m_imu.Read(buf.data(), buf.size(), 100);
        if (n < 0) { LOGW("[xreal] IMU отключился — переподключение"); m_imu.Close(); continue; }
        if (n == 0) {
            silentMs += 100;
            if (silentMs >= 500) { XrealImuCommand(m_imu, kImuStream, { 1 }); silentMs = 0; }   // поток заглох — включить снова
            continue;
        }
        ImuSample s;
        if (!ParseImu(buf.data(), n, s)) continue;
        silentMs = 0;
        m_streaming = true;
        ++m_samples;
        if (m_onSample) m_onSample(s);
    }
}
