#pragma once
#include "xr/XrealHid.h"
#include <atomic>
#include <thread>

// Отсчёт IMU очков в осях как у ar-drivers-rs: x вправо, y вверх, z назад (= камера
// приложения: правая система, взгляд по −Z). Гироскоп — рад/с, акселерометр — м/с².
struct ImuSample {
    uint64_t tUs = 0;           // время очков, мкс
    XMFLOAT3 gyro{}, acc{};
};

class XrealGlasses {
public:
    static constexpr uint16_t kVid = 0x3318, kPidAir2Ultra = 0x0426;
    static constexpr int kMcuIface = 0, kImuIface = 2;

    ~XrealGlasses() { Stop(); }

    // Есть ли очки (интерфейс MCU), без захвата IMU.
    static bool Present();
    std::string ReadCalibration();
    int  GetDisplayMode();                    // −1 — нет ответа
    // Поток IMU: onSample вызывается в потоке чтения (~1000 раз в секунду).
    bool Start(std::function<void(const ImuSample&)> onSample);
    void Stop();
    bool Streaming() const { return m_streaming.load(); }
    uint64_t Samples() const { return m_samples.load(); }

    static bool ParseImu(const uint8_t* p, int n, ImuSample& s);

private:
    void ThreadMain();
    bool OpenImu();

    XrealHid m_imu;
    std::thread m_thread;
    std::atomic<bool> m_run{ false }, m_streaming{ false };
    std::atomic<uint64_t> m_samples{ 0 };
    std::function<void(const ImuSample&)> m_onSample;
};
