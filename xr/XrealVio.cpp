#include "xr/XrealVio.h"
#include "xr/vit/vit_interface.h"
#include "xr/RoomFiles.h"
#include <fstream>
#include <iomanip>

struct XrealVio::Api {
    PFN_vit_tracker_create create = nullptr;
    PFN_vit_tracker_destroy destroy = nullptr;
    PFN_vit_tracker_start start = nullptr;
    PFN_vit_tracker_stop stop = nullptr;
    PFN_vit_tracker_push_imu_sample pushImu = nullptr;
    PFN_vit_tracker_push_img_sample pushImg = nullptr;
    PFN_vit_tracker_pop_pose popPose = nullptr;
    PFN_vit_pose_get_data poseData = nullptr;
    PFN_vit_pose_destroy poseDestroy = nullptr;
    PFN_vit_tracker_enable_extension enableExt = nullptr;
    PFN_vit_pose_get_features poseFeatures = nullptr;
};

// Варианты геометрии для проверки (переменные окружения): XREAL_VIO_QCONJ=0/1 — сопряжение
// кватерниона камеры (JPL → Гамильтон), XREAL_VIO_SWAP=1 — поменять камеры местами,
// XREAL_VIO_FLIP=1/2/3 — картинка: поворот 180° / отражение по горизонтали / по вертикали.
static int EnvInt(const char* n, int def) { char b[16]; size_t l = 0; return getenv_s(&l, b, n) == 0 && l > 1 ? atoi(b) : def; }

XrealVio::XrealVio() = default;
XrealVio::~XrealVio() { Stop(); }

static fs::path DllPath() { return RoomRuntime() / "basalt.dll"; }

bool XrealVio::Available(std::string* why) {
    if (!fs::exists(DllPath())) { if (why) *why = "нет basalt.dll рядом с программой"; return false; }
    if (XrealCamUsb::FindWinUsbPath().empty()) { if (why) *why = "камеры очков без драйвера WinUSB"; return false; }
    return true;
}

// Кватернион (x,y,z,w) ↔ матрица 3×3 (вектор-столбец: v' = R·v).
static void QuatToMat(const double q[4], double R[9]) {
    double x = q[0], y = q[1], z = q[2], w = q[3];
    R[0] = 1 - 2 * (y * y + z * z); R[1] = 2 * (x * y - z * w);     R[2] = 2 * (x * z + y * w);
    R[3] = 2 * (x * y + z * w);     R[4] = 1 - 2 * (x * x + z * z); R[5] = 2 * (y * z - x * w);
    R[6] = 2 * (x * z - y * w);     R[7] = 2 * (y * z + x * w);     R[8] = 1 - 2 * (x * x + y * y);
}
static void MatToQuat(const double R[9], double q[4]) {
    double t = R[0] + R[4] + R[8];
    if (t > 0) { double s = std::sqrt(t + 1) * 2; q[3] = 0.25 * s; q[0] = (R[7] - R[5]) / s; q[1] = (R[2] - R[6]) / s; q[2] = (R[3] - R[1]) / s; }
    else if (R[0] > R[4] && R[0] > R[8]) { double s = std::sqrt(1 + R[0] - R[4] - R[8]) * 2; q[3] = (R[7] - R[5]) / s; q[0] = 0.25 * s; q[1] = (R[1] + R[3]) / s; q[2] = (R[2] + R[6]) / s; }
    else if (R[4] > R[8]) { double s = std::sqrt(1 + R[4] - R[0] - R[8]) * 2; q[3] = (R[2] - R[6]) / s; q[0] = (R[1] + R[3]) / s; q[1] = 0.25 * s; q[2] = (R[5] + R[7]) / s; }
    else { double s = std::sqrt(1 + R[8] - R[0] - R[4]) * 2; q[3] = (R[3] - R[1]) / s; q[0] = (R[2] + R[6]) / s; q[1] = (R[5] + R[7]) / s; q[2] = 0.25 * s; }
}
static void MatMul(const double A[9], const double B[9], double C[9]) {
    for (int r = 0; r < 3; ++r) for (int c = 0; c < 3; ++c) C[r * 3 + c] = A[r * 3] * B[c] + A[r * 3 + 1] * B[3 + c] + A[r * 3 + 2] * B[6 + c];
}

bool XrealVio::WriteConfigs(const XrealCalib& cal, const fs::path& dir, fs::path& toml) {
    if (cal.slamCount < 2) { LOGW("[vio] в калибровке очков нет двух SLAM-камер"); return false; }
    fs::create_directories(dir);
    const fs::path calibFile = dir / "xreal_basalt_calib.json", configFile = dir / "xreal_basalt_config.json";
    toml = dir / "xreal_basalt.toml";
    auto g = [](const fs::path& p) { std::string s = p.string(); for (auto& c : s) if (c == '\\') c = '/'; return s; };

    // ── Калибровка Basalt ──
    std::ofstream c(calibFile);
    c.imbue(std::locale::classic());
    c << std::setprecision(12);
    c << "{\n  \"value0\": {\n    \"T_imu_cam\": [\n";
    for (int i = 0; i < 2; ++i) {
        const auto& s = cal.slam[i];
        // В очках поворот камеры — JPL; тот же поворот по Гамильтону — сопряжённый кватернион.
        const float qs = EnvInt("XREAL_VIO_QCONJ", 1) ? -1.0f : 1.0f;
        c << "      { \"px\": " << s.imuPosCam.x << ", \"py\": " << s.imuPosCam.y << ", \"pz\": " << s.imuPosCam.z
          << ", \"qx\": " << qs * s.imuRotCamJpl.x << ", \"qy\": " << qs * s.imuRotCamJpl.y << ", \"qz\": " << qs * s.imuRotCamJpl.z
          << ", \"qw\": " << s.imuRotCamJpl.w << " }" << (i ? "\n" : ",\n");
    }
    c << "    ],\n    \"intrinsics\": [\n";
    const char* kn[12] = { "k1", "k2", "k3", "k4", "k5", "k6", "p1", "p2", "s1", "s2", "s3", "s4" };
    for (int i = 0; i < 2; ++i) {
        const auto& s = cal.slam[i];
        c << "      { \"camera_type\": \"fisheye624\", \"intrinsics\": { \"fx\": " << s.fx << ", \"fy\": " << s.fy << ", \"cx\": " << s.cx << ", \"cy\": " << s.cy;
        for (int k = 0; k < 12; ++k) c << ", \"" << kn[k] << "\": " << s.kc[k];
        c << " } }" << (i ? "\n" : ",\n");
    }
    // Шумы IMU из калибровки очков: [гироскоп, дрейф гироскопа, акселерометр, дрейф акселерометра]
    // (с запасом ×2 — устойчивее к вибрациям на голове).
    const double gn = cal.imuNoises[0] > 0 ? cal.imuNoises[0] * 2 : 0.0005, gb = cal.imuNoises[1] > 0 ? cal.imuNoises[1] * 2 : 0.0001;
    const double an = cal.imuNoises[2] > 0 ? cal.imuNoises[2] * 2 : 0.016, ab = cal.imuNoises[3] > 0 ? cal.imuNoises[3] * 2 : 0.001;
    c << "    ],\n    \"resolution\": [[" << cal.slam[0].w << ", " << cal.slam[0].h << "], [" << cal.slam[1].w << ", " << cal.slam[1].h << "]],\n"
      << "    \"calib_accel_bias\": [0, 0, 0, 0, 0, 0, 0, 0, 0],\n"
      << "    \"calib_gyro_bias\": [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0],\n"
      << "    \"imu_update_rate\": 1000.0,\n"
      << "    \"accel_noise_std\": [" << an << ", " << an << ", " << an << "],\n"
      << "    \"gyro_noise_std\": [" << gn << ", " << gn << ", " << gn << "],\n"
      << "    \"accel_bias_std\": [" << ab << ", " << ab << ", " << ab << "],\n"
      << "    \"gyro_bias_std\": [" << gb << ", " << gb << ", " << gb << "],\n"
      << "    \"cam_time_offset_ns\": 0,\n    \"vignette\": []\n  }\n}\n";
    c.close();

    // ── Настройки VIO: пресет Monado для гарнитур (msdmo) с поправками под камеры очков ──
    fs::path preset = RoomRuntime() / "msdmo_config.json";
    std::string cfg;
    { auto b = ReadFileBytes(preset); cfg.assign(b.begin(), b.end()); }
    if (cfg.empty()) { LOGW("[vio] нет пресета настроек VIO: %s", preset.string().c_str()); return false; }
    // Безопасный радиус: углы кадра 480×640 у fisheye тёмные (виньетирование).
    auto setNum = [&](const std::string& key, const std::string& val) {
        size_t p = cfg.find("\"" + key + "\"");
        if (p == std::string::npos) return;
        size_t colon = cfg.find(':', p), end = cfg.find_first_of(",\n}", colon + 1);
        cfg.replace(colon + 1, end - colon - 1, " " + val);
    };
    setNum("config.optical_flow_image_safe_radius", "330.0");
    WriteFileBytes(configFile, cfg.data(), cfg.size());

    std::ofstream t(toml);
    t << "show-gui=0\ncam-calib=\"" << g(calibFile) << "\"\nconfig-path=\"" << g(configFile) << "\"\n"
      << "marg-data=\"\"\nprint-queue=0\nuse-double=0\ndeterministic=0\nnum-threads=0\n";
    return true;
}

bool XrealVio::Start(const XrealCalib& cal, const fs::path& workDir) {
    Stop();
    std::string why;
    if (!Available(&why)) { LOGW("[vio] 6DoF недоступен: %s", why.c_str()); return false; }
    fs::path toml;
    if (!WriteConfigs(cal, workDir, toml)) return false;
    m_dll = LoadLibraryExW(DllPath().c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!m_dll) { LOGW("[vio] не загрузить basalt.dll: %lu", GetLastError()); return false; }
    m_api = std::make_unique<Api>();
    auto F = [&](auto& f, const char* n) { f = reinterpret_cast<std::remove_reference_t<decltype(f)>>(GetProcAddress(m_dll, n)); return f != nullptr; };
    if (!F(m_api->create, "vit_tracker_create") || !F(m_api->destroy, "vit_tracker_destroy") || !F(m_api->start, "vit_tracker_start")
        || !F(m_api->stop, "vit_tracker_stop") || !F(m_api->pushImu, "vit_tracker_push_imu_sample") || !F(m_api->pushImg, "vit_tracker_push_img_sample")
        || !F(m_api->popPose, "vit_tracker_pop_pose") || !F(m_api->poseData, "vit_pose_get_data") || !F(m_api->poseDestroy, "vit_pose_destroy")
        || !F(m_api->enableExt, "vit_tracker_enable_extension") || !F(m_api->poseFeatures, "vit_pose_get_features")) {
        LOGW("[vio] в basalt.dll нет функций VIT");
        FreeLibrary(m_dll); m_dll = nullptr; m_api.reset();
        return false;
    }
    std::string tomlStr = toml.string();
    vit_config_t vc{};
    vc.file = tomlStr.c_str();
    vc.cam_count = 2;
    vc.imu_count = 1;
    vc.show_ui = false;
    vit_tracker_t* tr = nullptr;
    if (m_api->create(&vc, &tr) != VIT_SUCCESS || !tr) { LOGW("[vio] трекер не создан"); FreeLibrary(m_dll); m_dll = nullptr; return false; }
    m_api->enableExt(tr, VIT_TRACKER_EXTENSION_POSE_FEATURES, true);   // признаки по камерам — диагностика
    m_swap = EnvInt("XREAL_VIO_SWAP", 0) != 0;
    m_flip = EnvInt("XREAL_VIO_FLIP", 0);
    LOGI("[vio] вариант: сопряжение %d, камеры местами %d, картинка %d", EnvInt("XREAL_VIO_QCONJ", 1), (int)m_swap, m_flip);
    if (m_api->start(tr) != VIT_SUCCESS) { LOGW("[vio] трекер не запустился"); m_api->destroy(tr); FreeLibrary(m_dll); m_dll = nullptr; return false; }
    m_tracker = tr;
    m_run = true;
    m_popper = std::thread([this] { PopLoop(); });
    m_cam.Start([this](const StereoFrame& f) { OnStereo(f); });
    LOGI("[vio] Basalt запущен (камеры: WinUSB, конфиг %s)", tomlStr.c_str());
    return true;
}

void XrealVio::Stop() {
    m_cam.Stop();
    m_run = false;
    if (m_popper.joinable()) m_popper.join();
    if (m_tracker) {
        m_api->stop((vit_tracker_t*)m_tracker);
        m_api->destroy((vit_tracker_t*)m_tracker);
        m_tracker = nullptr;
    }
    if (m_dll) { FreeLibrary(m_dll); m_dll = nullptr; }
    m_api.reset();
    std::lock_guard lk(m_mx);
    m_have = false;
}

void XrealVio::PushImu(const ImuSample& s) {
    if (!m_tracker) return;
    vit_imu_sample_t v{};
    v.timestamp = (int64_t)s.tUs * 1000;
    // Оси приложения (y вверх, z назад) → оси калибровки очков (y вниз, z вперёд).
    v.ax = s.acc.x; v.ay = -s.acc.y; v.az = -s.acc.z;
    v.wx = s.gyro.x; v.wy = -s.gyro.y; v.wz = -s.gyro.z;
    m_api->pushImu((vit_tracker_t*)m_tracker, &v);
    m_lastImuNs = v.timestamp;
    ++m_imuPushed;
}

void XrealVio::OnStereo(const StereoFrame& f) {
    if (!m_tracker) return;
    // Пара — с одной меткой (левой камеры): камеры экспонируются одновременно (Δ ~20 мкс).
    const int64_t ts = (int64_t)f.tsNs[0];
    // Очереди IMU и кадров у трекера свои и потокобезопасны: общая блокировка давала тупик
    // (push кадра ждёт место в очереди, обработка — IMU, который ждал блокировку).
    static thread_local std::vector<uint8_t> flipped[2];
    for (uint32_t i = 0; i < 2; ++i) {
        const std::vector<uint8_t>& src = f.img[m_swap ? 1 - i : i];
        const uint8_t* px = src.data();
        if (m_flip) {   // вариант ориентации картинки (проверка геометрии)
            auto& d = flipped[i]; d.resize(src.size());
            const uint32_t W = StereoFrame::W, H = StereoFrame::H;
            for (uint32_t y = 0; y < H; ++y) for (uint32_t x = 0; x < W; ++x) {
                uint32_t sx = x, sy = y;
                if (m_flip == 1) { sx = W - 1 - x; sy = H - 1 - y; } else if (m_flip == 2) sx = W - 1 - x; else if (m_flip == 3) sy = H - 1 - y;
                d[(size_t)y * W + x] = src[(size_t)sy * W + sx];
            }
            px = d.data();
        }
        vit_img_sample_t im{};
        im.cam_index = i;
        im.timestamp = ts;
        im.data = const_cast<uint8_t*>(px);
        im.width = StereoFrame::W; im.height = StereoFrame::H;
        im.stride = StereoFrame::W; im.size = StereoFrame::W * StereoFrame::H;
        im.format = VIT_IMAGE_FORMAT_L8;
        m_api->pushImg((vit_tracker_t*)m_tracker, &im);
    }

}

void XrealVio::PopLoop() {
    SetThreadDescription(GetCurrentThread(), L"xreal-vio-pop");
    while (m_run) {
        vit_pose_t* p = nullptr;
        if (m_api->popPose((vit_tracker_t*)m_tracker, &p) != VIT_SUCCESS || !p) { Sleep(1); continue; }
        vit_pose_data_t d{};
        m_api->poseData(p, &d);
        for (uint32_t ci = 0; ci < 2; ++ci) {
            vit_pose_features_t pf{};
            if (m_api->poseFeatures(p, ci, &pf) == VIT_SUCCESS) {
                int withDepth = 0;
                for (uint32_t k = 0; k < pf.count; ++k) if (pf.features[k].depth > 0) ++withDepth;
                m_feat[ci] = (int)pf.count; m_featDepth[ci] = withDepth;
            }
        }
        m_api->poseDestroy(p);
        // Мир Basalt (z вверх) → мир приложения (y вверх): (x, y, z) → (x, z, −y).
        // Поворот IMU: R_app = M · R_basalt · D, D — оси приложения → оси калибровки (diag 1, −1, −1).
        double qb[4] = { d.ox, d.oy, d.oz, d.ow }, Rb[9], RbD[9], R[9], q[4];
        QuatToMat(qb, Rb);
        const double D[9] = { 1, 0, 0, 0, -1, 0, 0, 0, -1 };
        const double M[9] = { 1, 0, 0, 0, 0, 1, 0, -1, 0 };
        MatMul(Rb, D, RbD);
        MatMul(M, RbD, R);
        MatToQuat(R, q);
        VioPose vp;
        vp.features[0]=m_feat[0].load(); vp.features[1]=m_feat[1].load();
        vp.tNs = (uint64_t)d.timestamp;
        vp.pos = { d.px, d.pz, -d.py };
        vp.vel = { d.vx, d.vz, -d.vy };
        vp.rot = { (float)q[0], (float)q[1], (float)q[2], (float)q[3] };
        {
            std::lock_guard lk(m_mx);
            m_last = vp; m_have = true;
        }
        ++m_poses;
    }
}

bool XrealVio::Latest(VioPose& out) const {
    std::lock_guard lk(m_mx);
    if (!m_have) return false;
    out = m_last;
    return true;
}

std::string XrealVio::Status() const {
    char b[200];
    snprintf(b, sizeof(b), "кадров %llu · поз %llu · IMU %llu · признаков L %d (%d с глубиной), R %d (%d)", (unsigned long long)m_cam.Frames(),
             (unsigned long long)m_poses.load(), (unsigned long long)m_imuPushed.load(), m_feat[0].load(), m_featDepth[0].load(), m_feat[1].load(), m_featDepth[1].load());
    return b;
}
