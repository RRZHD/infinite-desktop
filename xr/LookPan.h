#pragma once
#include <cmath>

// Continuous displacement on a flat desktop. Keep subpixel movement until it
// becomes visible, and take the short arc across the +/-pi yaw boundary.
class LookPan {
    bool anchored = false;
    double lastYaw = 0, lastPitch = 0;
    double remainderX = 0, remainderY = 0;
public:
    void Reset() { *this = {}; }
    void Step(double yaw, double pitch, double pixelsPerRad, int& dx, int& dy) {
        dx = dy = 0;
        if (anchored) {
            remainderX += std::remainder(yaw - lastYaw, 6.283185307179586) * pixelsPerRad;
            remainderY -= (pitch - lastPitch) * pixelsPerRad;
            dx = static_cast<int>(std::round(remainderX));
            dy = static_cast<int>(std::round(remainderY));
            remainderX -= dx;
            remainderY -= dy;
        }
        anchored = true;
        lastYaw = yaw;
        lastPitch = pitch;
    }
};
