#pragma once

// What the OpenGL view draws: a lit mesh over a gradient backdrop, an optional floor grid and
// optional X/Y/Z axes with labels, plus the scene math shared with the CPU renderer.

#include "mesh.h"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace render {
// RGB bytes follow the position and normal. The fourth byte indicates an imported colour.
struct Vertex { stl::Point p, n; uint32_t color{}; };
static_assert(sizeof(Vertex) == 28);

struct ColorVertex { float x, y, z, r, g, b, a; };

struct Scene {
    stl::View view;
    bool perspective{};              // perspective camera, otherwise orthographic
    int width{}, height{};
    COLORREF background{}, model{};
    bool modelColors{};
    std::vector<ColorVertex> grid;   // line list in model space, empty when hidden
    bool axes{};
    stl::Point origin{};             // axis origin in model space
    float axisLength{};
    uint32_t first = 0, count = UINT32_MAX;   // vertex range to draw (one part, or everything)
    // Model placement applied before the view: p' = (p - offset) * scale. Used to show one part
    // on its own, centred and filling the view as if it had been opened alone.
    stl::Point offset{};
    float scale = 1;
};

// ---- Shared scene math -------------------------------------------------------------------

// Row-major matrices for row vectors (p * M). Eye space has x right, y up and z toward the
// viewer, with the camera at the origin and the model centre at (0, 0, -distance).
struct Matrices {
    float rotation[4][4];     // model -> eye directions (normals)
    float modelView[4][4];    // model -> eye, including the scene placement
    float projection[4][4];   // eye -> clip, depth in [0, 1] (the vertex shader remaps it for OpenGL)
    float transform[4][4];    // model -> clip
};
Matrices SceneMatrices(const Scene& scene);
// Model point to normalised device coordinates (x, y in [-1, 1], depth in [0, 1]). Returns
// false when the point is behind the camera.
bool Project(const float transform[4][4], stl::Point p, float ndc[3]);

// Top and bottom colours of the backdrop gradient.
void Backdrop(COLORREF background, float top[3], float bottom[3]);

// Light rig shared by the OpenGL shaders (eye-space directions, normalised).
struct Lighting {
    float key[3], fill[3];
    float keyDiffuse, keySpecular, fillDiffuse[3], ambient, shininess;
};
Lighting Lights();

inline constexpr float AxisColors[3][3] = {{0.94f, 0.36f, 0.36f}, {0.45f, 0.84f, 0.38f}, {0.36f, 0.58f, 1.f}};
inline constexpr wchar_t AxisNames[3] = {L'X', L'Y', L'Z'};
}
