#pragma once
#include "xr/Platform.h"

// HID-интерфейс очков XREAL (Air 2 Ultra: VID 3318, PID 0426). Протокол — из ar-drivers-rs
// (src/nreal_air.rs) и F:\workspace\xreal\README.md:
//   MI_00 — MCU: команды (режим дисплея и др.), отчёт 64 байта;
//   MI_02 — IMU: поток датчиков ~1000 Гц и команды IMU (калибровка), отчёт 512 байт;
//   MI_03 — UVC-камера (серые камеры для 6DoF) — не HID.
// В Windows первый байт записи — Report ID (0), за ним пакет (без него очки отвечают
// «Неверная функция» — ошибка VertoXR).
class XrealHid {
public:
    XrealHid() = default;
    ~XrealHid() { Close(); }
    XrealHid(const XrealHid&) = delete;
    XrealHid& operator=(const XrealHid&) = delete;

    bool Open(uint16_t vid, uint16_t pid, int iface);   // false — интерфейс не найден / не открыт
    void Close();
    bool IsOpen() const { return m_h != INVALID_HANDLE_VALUE; }

    bool Write(const uint8_t* payload, size_t n);
    // Один входной отчёт без Report ID: число байт, 0 — тайм-аут (запрос остаётся ждать
    // следующего вызова), -1 — ошибка (устройство отключено).
    int Read(uint8_t* out, size_t cap, uint32_t timeoutMs);

    uint16_t InLen() const { return m_inLen; }
    uint16_t OutLen() const { return m_outLen; }

private:
    HANDLE m_h = INVALID_HANDLE_VALUE;
    HANDLE m_readEvent = nullptr, m_writeEvent = nullptr;
    OVERLAPPED m_readOv{};
    bool m_pending = false;
    std::vector<uint8_t> m_buf;
    uint16_t m_inLen = 0, m_outLen = 0;
};

uint32_t XrealCrc32(const uint8_t* p, size_t n);

// Команды очков. Ответ — данные ответа (без заголовка) или пусто при тайм-ауте.
// MCU (MI_00):  0xFD | crc32 | len u16 = data+17 | req_id u32 | ts u32 | cmd u16 | reserved[5] | data
std::optional<std::vector<uint8_t>> XrealMcuCommand(XrealHid& mcu, uint16_t cmd, const std::vector<uint8_t>& data);
// IMU (MI_02):  0xAA | crc32 | len u16 = data+3 | cmd u8 | data. Ответ ищется среди
// пакетов потока; onOther получает пакеты, пришедшие не в ответ (поток датчиков).
std::optional<std::vector<uint8_t>> XrealImuCommand(XrealHid& imu, uint8_t cmd, const std::vector<uint8_t>& data,
                                                    const std::function<void(const uint8_t*, int)>& onOther = {});
