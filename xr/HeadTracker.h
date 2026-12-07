#pragma once
#include "xr/XrealGlasses.h"


// Поза головы для VR. Ориентация — фильтр Mahony по IMU очков (порт XrealTrack):
// мир выровнен по гравитации (Y вверх), наклоны держатся по акселерометру, рысканье
// может медленно дрейфовать (магнитометр не используется). Смещение гироскопа — из
// файла сразу, затем уточняется по окнам покоя (очки на столе / голова неподвижна).
struct HeadPose {
    XMFLOAT4 orient{ 0, 0, 0, 1 };   // датчик → мир после перецентровки (оси датчика = оси камеры)
    bool valid = false;
};

class HeadTracker {
public:
    void SetBiasFile(const fs::path& p);
    void Reset();
    void Push(const ImuSample& s);                 // поток IMU
    HeadPose Pose(float predictSec) const;          // поток кадра: поза с упреждением
    bool BiasCalibrated() const { std::lock_guard lk(m_mx); return m_biasCalibrated; }
    float StillFraction() const { std::lock_guard lk(m_mx); return m_lastStill ? 1.0f : 0.0f; }
    XMFLOAT3 Bias() const { std::lock_guard lk(m_mx); return m_bias; }

private:
    void SaveBias();

    mutable std::mutex m_mx;
    fs::path m_biasFile;
    // Ориентация датчик → мир (кватернион XMFLOAT4 x,y,z,w), опорное рысканье перецентровки.
    XMFLOAT4 m_q{ 0, 0, 0, 1 };
    XMFLOAT4 m_ref{ 0, 0, 0, 1 };
    XMFLOAT3 m_integ{ 0, 0, 0 };
    XMFLOAT3 m_bias{ 0, 0, 0 };
    XMFLOAT3 m_lastW{ 0, 0, 0 };      // угловая скорость без смещения — для упреждения
    bool m_init = false, m_biasCalibrated = false, m_lastStill = false;
    uint64_t m_prevTs = 0;
    // Начальное «вверх» по акселерометру.
    XMFLOAT3 m_upSum{ 0, 0, 0 };
    int m_upN = 0;
    // Окна по 250 отсчётов (~0,25 с) для оценки смещения гироскопа.
    XMFLOAT3 m_wSum{}, m_wSq{};
    int m_wN = 0;
    std::vector<XMFLOAT3> m_quietMeans;   // подряд «тихие» окна для первичной калибровки
    int m_saveCountdown = 0;
};
