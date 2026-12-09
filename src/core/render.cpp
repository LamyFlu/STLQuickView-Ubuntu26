#include "render.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace render {
namespace {
void Multiply(const double a[4][4], const double b[4][4], double out[4][4]) {
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) {
            double sum = 0;
            for (int k = 0; k < 4; ++k) sum += a[i][k] * b[k][j];
            out[i][j] = sum;
        }
}

void Store(const double in[4][4], float out[4][4]) {
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) out[i][j] = float(in[i][j]);
}
}

Matrices SceneMatrices(const Scene& scene) {
    const auto& view = scene.view;
    const double cy = std::cos(view.yaw), sy = std::sin(view.yaw);
    const double cp = std::cos(view.pitch), sp = std::sin(view.pitch);
    // eye = (cy x - sy y,  sp (sy x + cy y) + cp z,  -cp (sy x + cy y) + sp z)
    const double rotation[4][4] = {
        {cy, sp * sy, -cp * sy, 0},
        {-sy, sp * cy, -cp * cy, 0},
        {0, cp, sp, 0},
        {0, 0, 0, 1}};
    // Placement p' = (p - offset) * scale, then the camera pulled back along z.
    const double s = scene.scale;
    const double distance = scene.perspective ? stl::CameraDistance(view.zoom) : 3.0;
    const double place[4][4] = {
        {s, 0, 0, 0},
        {0, s, 0, 0},
        {0, 0, s, 0},
        {-scene.offset.x * s, -scene.offset.y * s, -scene.offset.z * s, 1}};
    double turned[4][4], modelView[4][4];
    Multiply(place, rotation, turned);
    std::memcpy(modelView, turned, sizeof(turned));
    modelView[3][2] -= distance;

    // One model unit at the model centre spans 0.89 * min(width, height) * zoom pixels in both
    // modes; pan shifts the image in normalised device units.
    const int width = std::max(1, scene.width), height = std::max(1, scene.height);
    const double unit = 0.89 * std::min(width, height) * view.zoom;
    const double sx = 2 * unit / width, syy = 2 * unit / height;
    const double px = 2 * view.panX, py = -2 * view.panY;
    double projection[4][4]{};
    if (scene.perspective) {
        // Depth covers 2 units either side of the centre, as the orthographic view does.
        const double nearest = std::max(0.05, distance - 2), farthest = distance + 2;
        const double a = farthest / (farthest - nearest), b = -farthest * nearest / (farthest - nearest);
        projection[0][0] = sx * distance;
        projection[1][1] = syy * distance;
        projection[2][0] = -px;        // pan: x_clip += px * w with w = -z
        projection[2][1] = -py;
        projection[2][2] = -a;
        projection[2][3] = -1;
        projection[3][2] = b;
    } else {
        // Eye z in [-distance + 2, -distance - 2] (near to far) maps onto [0, 1].
        projection[0][0] = sx;
        projection[1][1] = syy;
        projection[2][2] = -0.25;
        projection[3][0] = px;
        projection[3][1] = py;
        projection[3][2] = (2 - distance) * 0.25;
        projection[3][3] = 1;
    }
    double transform[4][4];
    Multiply(modelView, projection, transform);
    Matrices out;
    Store(rotation, out.rotation);
    Store(modelView, out.modelView);
    Store(projection, out.projection);
    Store(transform, out.transform);
    return out;
}

bool Project(const float m[4][4], stl::Point p, float ndc[3]) {
    float clip[4];
    for (int j = 0; j < 4; ++j) clip[j] = p.x * m[0][j] + p.y * m[1][j] + p.z * m[2][j] + m[3][j];
    if (clip[3] <= 1e-6f) {
        ndc[0] = ndc[1] = ndc[2] = 0;
        return false;
    }
    for (int j = 0; j < 3; ++j) ndc[j] = clip[j] / clip[3];
    return true;
}

void Backdrop(COLORREF background, float top[3], float bottom[3]) {
    const int channel[3] = {GetRValue(background), GetGValue(background), GetBValue(background)};
    const int lift[3] = {22, 24, 28};
    for (int i = 0; i < 3; ++i) {
        top[i] = std::clamp(channel[i] + lift[i], 0, 255) / 255.f;
        bottom[i] = std::clamp(channel[i] - 8, 0, 255) / 255.f;
    }
}

Lighting Lights() {
    Lighting light{{0.32f, 0.53f, 0.78f}, {-0.55f, -0.25f, 0.45f}, 0.74f, 0.28f * 0.35f,
                   {0.20f, 0.22f, 0.26f}, 0.30f, 40.f};
    for (float* v : {light.key, light.fill}) {
        const float length = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        for (int i = 0; i < 3; ++i) v[i] /= length;
    }
    return light;
}
}
