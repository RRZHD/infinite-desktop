#pragma once
#include "xr/XrealCalib.h"
#include "xr/XrealGlasses.h"
#include "xr/XrealCamUsb.h"

// 6DoF: визуально-инерциальная одометрия Basalt (форк Monado, интерфейс VIT) по двум
// серым камерам очков и их IMU. basalt.dll подгружается во время работы — без неё
// приложение остаётся в 3DoF. Калибровка Basalt и настройки VIO генерируются из заводской
// калибровки очков (fisheye624, позы камер относительно IMU, шумы IMU).
//
// Оси: IMU и камеры подаются в осях калибровки очков (как OpenCV: x вправо, y вниз,
// z вперёд); мир Basalt — z вверх. Наружу — в осях приложения (x вправо, y вверх, z назад).
struct VioPose {
    uint64_t tNs = 0;            // часы очков
    XMFLOAT3 pos{};              // IMU в мире VIO (оси приложения), м
    XMFLOAT4 rot{ 0, 0, 0, 1 };  // IMU (оси приложения) → мир VIO
    int features[2]{};
    XMFLOAT3 vel{};              // м/с
};

class XrealVio {
public:
    XrealVio();
    ~XrealVio();
    static bool Available(std::string* why = nullptr);   // basalt.dll рядом с exe

    bool Start(const XrealCalib& cal, const fs::path& workDir);
    void Stop();
    void StopCameras() { m_cam.Stop(); }
    bool Running() const { return m_tracker != nullptr; }

    void PushImu(const ImuSample& s);                // поток IMU (оси приложения)
    bool Latest(VioPose& out) const;                 // последняя поза
    uint64_t Poses() const { return m_poses.load(); }
    uint64_t Frames() const { return m_cam.Frames(); }
    std::string Status() const;
private:
    void OnStereo(const StereoFrame& f);
    void PopLoop();
    bool WriteConfigs(const XrealCalib& cal, const fs::path& dir, fs::path& toml);

    HMODULE m_dll = nullptr;
    struct Api;
    std::unique_ptr<Api> m_api;
    void* m_tracker = nullptr;          // vit_tracker_t*
    XrealCamUsb m_cam;
    std::thread m_popper;
    std::atomic<bool> m_run{ false };
    std::atomic<uint64_t> m_poses{ 0 }, m_imuPushed{ 0 };
    std::atomic<int64_t> m_lastImuNs{ 0 };
    mutable std::mutex m_mx;
    VioPose m_last;
    bool m_have = false;
    bool m_swap = false;                // проверка геометрии: камеры местами
    int m_flip = 0;                     // проверка геометрии: ориентация картинки
    std::atomic<int> m_feat[2] = {}, m_featDepth[2] = {};
};
