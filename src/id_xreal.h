#pragma once
enum class XrStatus { Waiting, Tracking, Paused };
void StartXreal(const wchar_t* biasPath);
void StopXreal();
XrStatus XrealStatus();
void ToggleXreal();
void CenterXreal();
float XrealRollDegrees();
bool XrealDisplayActive();
bool DrawXrealRoll(float degrees);
void CloseXrealRoll();
void XrealPan(bool suspend, int& dx, int& dy);
constexpr int XrPauseKey = 0x2100;
