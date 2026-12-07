#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <DirectXMath.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

using namespace DirectX;
namespace fs = std::filesystem;
template<class... Args> inline void XrLog(const char* fmt, Args... args) {
    char message[512];
    _snprintf_s(message, sizeof(message), _TRUNCATE, fmt, args...);
    OutputDebugStringA(message);
    OutputDebugStringA("\n");
}
#define LOGI XrLog
#define LOGW XrLog
#pragma comment(lib, "hid.lib")
#pragma comment(lib, "setupapi.lib")
