#pragma once

#include "compat.h"
#include <array>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace stl {
constexpr size_t MaxBytes = 128ull * 1024 * 1024;
constexpr size_t MaxFaces = 2'000'000;
// Raised limits, used only after the user confirms loading an oversized model.
constexpr size_t ExtendedBytes = 2048ull * 1024 * 1024;
constexpr size_t ExtendedFaces = 30'000'000;

struct Limits {
    uint64_t bytes = MaxBytes;
    size_t faces = MaxFaces;
};
inline constexpr Limits ExtendedLimits{ExtendedBytes, ExtendedFaces};

// Thrown when a file exceeds the limits it is being loaded with.
class TooLarge : public std::runtime_error {
public:
    TooLarge(const std::string& message, uint64_t faceCount, uint64_t byteCount)
        : std::runtime_error(message), faces(faceCount), bytes(byteCount) {}
    uint64_t faces;   // exact face count when known up front (binary STL), otherwise 0
    uint64_t bytes;   // file size when the size was the reason, otherwise 0
};

struct Point { float x, y, z; };
struct Triangle { Point a, b, c; };
struct Mesh {
    std::vector<Triangle> triangles;
    // Optional per-corner RGB in COLORREF order. Zero uses the viewer's model colour.
    std::vector<std::array<uint32_t, 3>> colors;
    double width{}, depth{}, height{};
    // Triangles are stored as (file - center) / diameter.
    double center[3]{}, diameter{};
    Point ToModel(double x, double y, double z) const {
        return {float((x - center[0]) / diameter), float((y - center[1]) / diameter),
                float((z - center[2]) / diameter)};
    }
};
struct View {
    double yaw = 0.65, pitch = 0.50, zoom = 1, panX = 0, panY = 0;
};
// Perspective camera distance from the model centre, in model units (the model has a unit
// diameter). Like Cura, the camera has a fixed field of view of about 30 degrees across the
// shorter side, and zooming moves the camera toward the model. Once it reaches the model's
// bounding sphere, zoom narrows the field of view instead so the camera never ends up inside.
// The apparent size at the model centre always matches the orthographic view at the same zoom.
inline double CameraDistance(double zoom) {
    const double distance = 2.1 / (zoom > 0 ? zoom : 1);
    return distance < 0.62 ? 0.62 : distance;
}
// How Render projects and places the mesh: p' = (p - offset) * scale before the view.
struct Camera {
    bool perspective{};
    Point offset{};
    float scale = 1;
};
struct Palette {
    COLORREF background = RGB(20, 24, 30);   // a shade under the graphite interface
    COLORREF model = RGB(204, 207, 212);   // light grey
};
struct Frame {
    int width{}, height{};
    std::vector<uint32_t> pixels;
};

// Extra facts about an STL file, for the viewer's parts list and colour notice.
struct StlInfo {
    struct Solid { std::string name; size_t first; };   // ASCII "solid <name>" blocks
    std::vector<Solid> solids;
    bool color{};                                         // binary colour attributes present
};
// `loadColors` fills Mesh::colors from binary STL facet colours (see StlInfo::color).
Mesh Parse(std::span<const char> data, StlInfo* info = nullptr, Limits limits = {}, bool loadColors = false);
// Validates the triangles, records size and centre, and rescales them to a unit diameter.
void Normalize(Mesh& mesh);
// Interface themes, stored as the "Theme" setting. Automatic follows the desktop's colour scheme.
enum ThemeMode : unsigned long { ThemeAuto = 0, ThemeDark = 1, ThemeLight = 2, ThemeCustom = 3 };
struct Theme {
    bool dark;
    COLORREF view;                                  // 3D view background
    COLORREF chrome, rule, text, muted;             // header, status bar, dividers, text
    COLORREF accent, accentHover, accentPressed;    // fill of the main button
    COLORREF accentText;                            // accent used as text or a thin line
    COLORREF ink;                                   // text on the accent
};
inline bool IsDarkColor(COLORREF c) { return 299 * GetRValue(c) + 587 * GetGValue(c) + 114 * GetBValue(c) < 128000; }
// Colour used to shade a model colour (COLORREF layout; the top byte is kept). Lighting multiplies
// the colour, so a black or near-black surface would stay flat black and lose its shape: such
// colours are lifted toward white, up to 22% for pure black, fading out by mid-dark colours.
inline uint32_t ShadeColor(uint32_t c) {
    const int r = c & 0xff, g = (c >> 8) & 0xff, b = (c >> 16) & 0xff;
    const int luma = (299 * r + 587 * g + 114 * b) / 1000;
    if (luma >= 80) return c;
    const int t = (80 - luma) * 22 / 80;   // percent toward white
    const auto lift = [t](int v) { return uint32_t(v + (255 - v) * t / 100); };
    return (c & 0xff000000u) | lift(r) | (lift(g) << 8) | (lift(b) << 16);
}
// `systemDark`: the desktop prefers dark (true when it cannot be told). Custom: the chosen
// background, with dark or light chrome to suit it.
Theme MakeTheme(ThemeMode mode, COLORREF customBackground, bool systemDark);
// transparent: background pixels get alpha 0, model pixels are opaque (premultiplied ARGB).
Frame Render(const Mesh& mesh, int width, int height, const View& view,
             size_t faceBudget, uint64_t pixelBudget, Palette palette = {}, bool transparent = false,
             size_t first = 0, size_t count = SIZE_MAX, Camera camera = {});
// Adjusts zoom and pan so the projected model fills `fill` (0..1) of a square frame.
View FitView(const Mesh& mesh, View view, double fill);
// Box-filters a frame rendered at `factor` times the output size.
Frame Downsample(const Frame& frame, int factor);
}
