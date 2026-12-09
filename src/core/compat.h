#pragma once
// The few Windows colour helpers the shared code was written with. A colour is 0x00BBGGRR.
#include <cstdint>

using BYTE = uint8_t;
using COLORREF = uint32_t;
constexpr COLORREF RGB(int r, int g, int b) {
    return COLORREF(r & 255) | (COLORREF(g & 255) << 8) | (COLORREF(b & 255) << 16);
}
constexpr int GetRValue(COLORREF c) { return int(c & 255); }
constexpr int GetGValue(COLORREF c) { return int((c >> 8) & 255); }
constexpr int GetBValue(COLORREF c) { return int((c >> 16) & 255); }
