#pragma once
struct ID2D1DeviceContext;
struct tagRECT;
void DrawXrealPeriphery(ID2D1DeviceContext* context, const tagRECT& monitor, const tagRECT& work, float degrees);
void ClearXrealPeriphery();
