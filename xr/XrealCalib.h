#pragma once
#include "xr/Platform.h"

// Заводская калибровка очков (JSON из очков, XrealGlasses::ReadCalibration). Всё — в осях
// приложения/IMU после пересчёта (x вправо, y вверх, z назад); в JSON оси как у OpenCV
// (x вправо, y вниз, z вперёд) — у векторов меняются знаки y и z, у кватернионов — qy и qz.
struct XrealCalib {
    bool valid = false;
    // Дисплеи (target = IMU): внутренние параметры в пикселях дисплея, поза относительно IMU.
    struct Display {
        float fx = 0, fy = 0, cx = 0, cy = 0;
        XMFLOAT3 pos{};               // центр проекции глаза относительно IMU, м
        XMFLOAT4 rot{ 0, 0, 0, 1 };   // поворот дисплея относительно IMU (Гамильтон)
    } display[2];
    uint32_t displayW = 1920, displayH = 1080;

    // Серые SLAM-камеры (модель fisheye624): для визуально-инерциальной одометрии (6DoF).
    struct SlamCamera {
        uint32_t w = 0, h = 0;
        float fx = 0, fy = 0, cx = 0, cy = 0;
        float kc[12]{};               // fisheye624: 6 радиальных, 2 тангенциальных, 4 тонкой призмы
        XMFLOAT3 imuPosCam{};         // положение камеры в осях IMU (как в JSON — оси OpenCV)
        XMFLOAT4 imuRotCamJpl{};      // поворот камеры (JPL, как в JSON)
    } slam[2];
    int slamCount = 0;
    float imuNoises[4]{};             // шумы IMU из калибровки (гироскоп, его дрейф, акселерометр, его дрейф)
    std::string serial;

    static XrealCalib Parse(const std::string& json);


    // Асимметричная проекция глаза (правая система, взгляд по −Z) по внутренним параметрам дисплея.
    XMMATRIX Projection(int eye, float nearZ, float farZ) const;
    float HorizontalFovDeg(int eye) const;
    float VerticalFovRad(int eye) const;
};
