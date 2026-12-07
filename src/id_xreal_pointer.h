#pragma once
#include <windows.h>
#include <d2d1.h>

HWND XrealPointerLayer(POINT point);
WORD XrealMouseKeys();

class XrealPointer {
public:
    void Update(HWND layer, RECT monitor, RECT workspace, float angle);
    void Close(HWND layer);
    static POINT CapturedSource(HWND receiver, POINT physical);
    static LPARAM CapturedClient(HWND receiver, UINT msg, LPARAM lp);
    static LRESULT CALLBACK WindowProc(HWND layer, UINT msg, WPARAM wp, LPARAM lp);

private:
    struct Hit { HWND root{}, window{}; int part{HTCLIENT}; POINT screen{}; };
    D2D1_MATRIX_3X2_F inverse{};
    RECT monitor{}, work{};
    HWND hover{};
    HCURSOR cursor{};
    bool canvasDrag{}, sendingLocal{};
    Hit pressed{};
    POINT gripAnchor{};
    RECT gripRect{};
    HWND lastClick{};
    POINT lastPosition{};
    DWORD lastTime{};
    UINT lastButton{};
    int lastPart{};
    bool draggingFrame{}, trackingLeave{};
    POINT Source(POINT physical) const;
    Hit Target(HWND layer, POINT source, HWND only=nullptr) const;
    POINT Native(HWND root, POINT source) const;
    void MoveFrame(POINT source);
    void Finish(HWND layer);
    void Dispatch(HWND layer, UINT msg, WPARAM wp, POINT physical);
};
