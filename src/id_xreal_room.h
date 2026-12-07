#pragma once
#include <windows.h>
#include <d2d1_1.h>

bool XrealRoomActive();
void ToggleXrealRoom();
void EndXrealRoom();
void AimXrealRoom();
void SelectRoomWindow(HWND window);
void PrepareRoomFrame(RECT monitor);
bool RoomWindowTransform(HWND window, const RECT& world, D2D1_MATRIX_4X4_F& transform);
void RoomWindowDrawn(HWND window);
void RoomStatusOverlay(ID2D1DeviceContext* ctx);
HWND RoomPointerAt(POINT display, HWND held, POINT& native);
