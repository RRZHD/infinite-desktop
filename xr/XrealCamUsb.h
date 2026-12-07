#pragma once
#include "xr/Platform.h"
#include <atomic>
#include <thread>

// Серые SLAM-камеры очков XREAL Air 2 Ultra напрямую через WinUSB (интерфейс MI_03 — драйвер
// WinUSB, ставится Zadig'ом: штатный usbvideo.sys не согласует поток этой камеры).
// Устройство — UVC: управление — интерфейс 3, поток — интерфейс 4, bulk-точка 0x84,
// единственный формат «YUY2 640×241 @ 60» — на деле сырой серый кадр ОДНОЙ камеры:
// 640·480 байт изображения, перемешанного кусками по 2400 байт, + служебная строка
// (метки времени, номер кадра, левая/правая). Кадры камер идут по очереди, пара — с
// одинаковым номером. Разбор — по xreal-vio-vr (parts/xreal.py, B. Berg, Ani) и
// конфигурации серых камер в libnr_api.so (Camera-OV580).
struct StereoFrame {
    static constexpr uint32_t W = 480, H = 640;   // портрет, как в калибровке очков (SLAM_camera resolution)
    std::vector<uint8_t> img[2];                   // 0 — левая, 1 — правая; W×H, 8 бит
    uint64_t tsNs[2] = {};                         // метка экспозиции каждой камеры (часы очков, нс)
    uint64_t pairTsUs = 0;                         // общая метка пары (мкс)
    int32_t seq = 0;
};

class XrealCamUsb {
public:
    ~XrealCamUsb() { Stop(); }
    // Есть ли интерфейс камер с драйвером WinUSB (путь интерфейса); пусто — нет.
    static std::wstring FindWinUsbPath();
    bool Start(std::function<void(const StereoFrame&)> onFrame);
    void Stop();
    bool Running() const { return m_run.load(); }
    uint64_t Frames() const { return m_frames.load(); }
    // Разбор одного сырого кадра (640·482 байт): изображение в портрет 480×640, служебные поля.
    static bool DecodeRaw(const uint8_t* raw, size_t n, std::vector<uint8_t>& out, bool& right, uint64_t& tsNs, uint64_t& pairUs, int32_t& seq);

private:
    void ThreadMain();
    std::thread m_thread;
    std::atomic<bool> m_run{ false };
    std::atomic<uint64_t> m_frames{ 0 };
    std::function<void(const StereoFrame&)> m_onFrame;
};
