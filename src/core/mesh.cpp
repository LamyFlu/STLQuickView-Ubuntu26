#include "mesh.h"
#include "strings.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string_view>

namespace stl {
namespace {
bool Space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }

class Text {
public:
    explicit Text(std::string_view source) : input(source) {}

    std::string_view Token() {
        while (!input.empty() && Space(input.front())) input.remove_prefix(1);
        size_t length = 0;
        while (length < input.size() && !Space(input[length])) ++length;
        const auto token = input.substr(0, length);
        input.remove_prefix(length);
        return token;
    }

    void Expect(std::string_view expected) {
        if (Token() != expected) throw std::runtime_error(lang::Utf8(IDS_ERR_STL_ASCII));
    }

    std::string_view RestOfLine() {
        const auto end = std::min(input.find_first_of("\r\n"), input.size());
        auto line = input.substr(0, end);
        input.remove_prefix(end);
        while (!line.empty() && Space(line.front())) line.remove_prefix(1);
        while (!line.empty() && Space(line.back())) line.remove_suffix(1);
        return line;
    }

    void SkipLine() {
        const auto end = input.find_first_of("\r\n");
        input.remove_prefix(std::min(end, input.size()));
    }

    float Number() {
        auto token = Token();
        if (token.starts_with('+')) token.remove_prefix(1);
        if (token.empty()) throw std::runtime_error(lang::Utf8(IDS_ERR_STL_MISSING_COORD));
        float value{};
        const auto [end, error] = std::from_chars(token.data(), token.data() + token.size(), value);
        if (error != std::errc{} || end != token.data() + token.size() || !std::isfinite(value))
            throw std::runtime_error(lang::Utf8(IDS_ERR_STL_COORD));
        return value;
    }

    Point Vertex() {
        Expect("vertex");
        return {Number(), Number(), Number()};
    }

private:
    std::string_view input;
};

Point Cross(Point a, Point b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
Point Subtract(Point a, Point b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }

float Edge(Point a, Point b, float x, float y) {
    return (b.x - a.x) * (y - a.y) - (b.y - a.y) * (x - a.x);
}
}

void Normalize(Mesh& mesh) {
    const double inf = std::numeric_limits<double>::infinity();
    double minimum[] = {inf, inf, inf};
    double maximum[] = {-inf, -inf, -inf};
    for (const auto& triangle : mesh.triangles) {
        for (const Point p : {triangle.a, triangle.b, triangle.c}) {
            const double coords[] = {p.x, p.y, p.z};
            for (int axis = 0; axis < 3; ++axis) {
                if (!std::isfinite(coords[axis])) throw std::runtime_error(lang::Utf8(IDS_ERR_COORD));
                minimum[axis] = std::min(minimum[axis], coords[axis]);
                maximum[axis] = std::max(maximum[axis], coords[axis]);
            }
        }
    }
    if (mesh.triangles.empty()) throw std::runtime_error(lang::Utf8(IDS_ERR_NO_TRIANGLES));
    mesh.width = maximum[0] - minimum[0];
    mesh.depth = maximum[1] - minimum[1];
    mesh.height = maximum[2] - minimum[2];
    const double diameter = std::sqrt(mesh.width * mesh.width + mesh.depth * mesh.depth +
                                      mesh.height * mesh.height);
    if (diameter == 0) throw std::runtime_error(lang::Utf8(IDS_ERR_NO_SURFACE));
    const double cx = (minimum[0] + maximum[0]) * 0.5;
    const double cy = (minimum[1] + maximum[1]) * 0.5;
    const double cz = (minimum[2] + maximum[2]) * 0.5;
    mesh.center[0] = cx;
    mesh.center[1] = cy;
    mesh.center[2] = cz;
    mesh.diameter = diameter;
    const double inverse = 1 / diameter;
    bool visible = false;
    for (auto& triangle : mesh.triangles) {
        for (Point* p : {&triangle.a, &triangle.b, &triangle.c}) {
            *p = {float((p->x - cx) * inverse), float((p->y - cy) * inverse),
                  float((p->z - cz) * inverse)};
        }
        if (!visible) {
            const auto n = Cross(Subtract(triangle.b, triangle.a), Subtract(triangle.c, triangle.a));
            visible = n.x != 0 || n.y != 0 || n.z != 0;
        }
    }
    if (!visible) throw std::runtime_error(lang::Utf8(IDS_ERR_NO_SURFACE));
}

namespace {
// Binary STL has no standard colour, but two conventions use each facet's 16-bit attribute word
// as 5-5-5 RGB:
// - VisCAM / SolidView: bit 15 set means the facet has a colour; red is in the high bits.
// - Materialise Magics: the header holds "COLOR=" and four bytes (R, G, B, A) for the whole
//   object; bit 15 clear means the facet has its own colour, with red in the low bits.
uint32_t Expand(unsigned r, unsigned g, unsigned b) {
    return 0xff000000u | RGB(r * 255 / 31, g * 255 / 31, b * 255 / 31);
}

std::vector<std::array<uint32_t, 3>> StlColors(std::span<const char> data, uint32_t count) {
    const std::string_view header(data.data(), 80);
    const size_t tag = header.find("COLOR=");
    const bool materialise = tag != std::string_view::npos && tag + 10 <= header.size();
    uint32_t objectColor = 0;
    if (materialise) {
        const auto* rgba = reinterpret_cast<const unsigned char*>(header.data() + tag + 6);
        objectColor = 0xff000000u | RGB(rgba[0], rgba[1], rgba[2]);
    }
    std::vector<std::array<uint32_t, 3>> colors(count);
    bool any = false;
    for (size_t i = 0; i < count; ++i) {
        uint16_t a{};
        std::memcpy(&a, data.data() + 84 + 50 * i + 48, sizeof a);
        const unsigned low = a & 31, mid = (a >> 5) & 31, high = (a >> 10) & 31;
        uint32_t color = 0;
        if (materialise) color = (a & 0x8000) ? objectColor : Expand(low, mid, high);
        else if (a & 0x8000) color = Expand(high, mid, low);
        colors[i] = {color, color, color};
        any = any || color;
    }
    if (!any) colors.clear();
    return colors;
}
}

Mesh Parse(std::span<const char> data, StlInfo* info, Limits limits, bool loadColors) {
    if (data.empty()) throw std::runtime_error(lang::Utf8(IDS_ERR_EMPTY_FILE));
    if (data.size() > limits.bytes) throw TooLarge(lang::Utf8(IDS_ERR_STL_TOO_LARGE), 0, data.size());
    Mesh mesh;
    uint32_t count{};
    if (data.size() >= 84) std::memcpy(&count, data.data() + 80, sizeof count);
    if (data.size() >= 84 && 84ull + 50ull * count == data.size()) {
        if (count > limits.faces) throw TooLarge(lang::Utf8(IDS_ERR_STL_TOO_MANY_FACES), count, 0);
        mesh.triangles.resize(count);
        static_assert(sizeof(Triangle) == 36);
        // Colour conventions: Materialise puts "COLOR=" in the header; VisCAM/SolidView set bit 15
        // of a facet's attribute word. Only the hint is gathered here, in the same pass; the
        // colours themselves are read when they are asked for.
        uint16_t attributes = 0;
        for (size_t i = 0; i < count; ++i) {
            const char* facet = data.data() + 84 + 50 * i;
            std::memcpy(&mesh.triangles[i], facet + 12, sizeof(Triangle));
            uint16_t attribute{};
            std::memcpy(&attribute, facet + 48, sizeof attribute);
            attributes |= attribute;
        }
        if (info)
            info->color = std::string_view(data.data(), 80).find("COLOR=") != std::string_view::npos ||
                          (attributes & 0x8000) != 0;
        if (loadColors) mesh.colors = StlColors(data, count);
    } else {
        auto source = std::string_view(data.data(), data.size());
        if (source.starts_with("\xef\xbb\xbf")) source.remove_prefix(3);
        Text text(source);
        for (auto token = text.Token(); !token.empty(); token = text.Token()) {
            if (token != "solid") throw std::runtime_error(lang::Utf8(IDS_ERR_STL_UNKNOWN));
            const auto name = text.RestOfLine();
            if (info) info->solids.push_back({std::string(name), mesh.triangles.size()});
            for (token = text.Token(); token != "endsolid"; token = text.Token()) {
                if (token != "facet") throw std::runtime_error(lang::Utf8(IDS_ERR_STL_FACET));
                text.Expect("normal");
                for (int axis = 0; axis < 3; ++axis) text.Number();
                text.Expect("outer");
                text.Expect("loop");
                const Triangle face{text.Vertex(), text.Vertex(), text.Vertex()};
                text.Expect("endloop");
                text.Expect("endfacet");
                if (mesh.triangles.size() >= limits.faces) throw TooLarge(lang::Utf8(IDS_ERR_STL_TOO_MANY_FACES), 0, 0);
                mesh.triangles.push_back(face);
            }
            text.SkipLine();
        }
    }
    Normalize(mesh);
    return mesh;
}

Theme MakeTheme(ThemeMode mode, COLORREF customBackground, bool systemDark) {
    const bool dark = mode == ThemeDark || (mode == ThemeAuto && systemDark) ||
                      (mode == ThemeCustom && IsDarkColor(customBackground));
    // Dark: graphite chrome, a darker view. Light: near-white chrome, a light grey view. Both keep
    // the amber accent; on light surfaces a deeper amber is used where it is text or a thin line.
    Theme theme = dark
        ? Theme{true, RGB(20, 24, 30), RGB(27, 32, 39), RGB(46, 54, 64), RGB(236, 239, 242), RGB(150, 160, 172),
                RGB(255, 181, 71), RGB(255, 197, 112), RGB(232, 156, 46), RGB(255, 181, 71), RGB(27, 32, 39)}
        : Theme{false, RGB(226, 230, 235), RGB(248, 249, 250), RGB(212, 217, 223), RGB(27, 32, 39), RGB(94, 104, 116),
                RGB(255, 181, 71), RGB(255, 197, 112), RGB(240, 166, 56), RGB(166, 96, 0), RGB(27, 32, 39)};
    if (mode == ThemeCustom) theme.view = customBackground;
    return theme;
}

Frame Render(const Mesh& mesh, int width, int height, const View& view,
             size_t faceBudget, uint64_t pixelBudget, Palette palette, bool transparent,
             size_t first, size_t count, Camera camera) {
    width = std::clamp(width, 1, 1600);
    height = std::clamp(height, 1, 1600);
    const size_t pixels = size_t(width) * height;
    const uint32_t background = transparent ? 0u : (uint32_t(GetRValue(palette.background)) << 16) |
                                (uint32_t(GetGValue(palette.background)) << 8) | GetBValue(palette.background);
    const uint32_t opaque = transparent ? 0xFF000000u : 0u;
    Frame frame{width, height, std::vector<uint32_t>(pixels, background)};
    std::vector<float> depth(pixels, -std::numeric_limits<float>::infinity());
    const float cy = float(std::cos(view.yaw)), sy = float(std::sin(view.yaw));
    const float cp = float(std::cos(view.pitch)), sp = float(std::sin(view.pitch));
    const float scale = float(0.89 * std::min(width, height) * view.zoom);
    const float ox = float(width * (0.5 + view.panX)), oy = float(height * (0.5 + view.panY));
    const float distance = float(CameraDistance(view.zoom));
    const float nearest = std::max(0.05f, distance - 2);
    // Eye space: x right, y up, z toward the viewer, after the camera placement.
    const auto toEye = [&](Point point) {
        point = {(point.x - camera.offset.x) * camera.scale, (point.y - camera.offset.y) * camera.scale,
                 (point.z - camera.offset.z) * camera.scale};
        const float away = sy * point.x + cy * point.y;
        return Point{cy * point.x - sy * point.y, sp * away + cp * point.z, sp * point.z - cp * away};
    };
    // Screen position; z grows toward the viewer (1 / distance in perspective, which
    // interpolates linearly across the screen).
    const auto project = [&](Point eye) {
        if (!camera.perspective) return Point{ox + scale * eye.x, oy - scale * eye.y, eye.z};
        const float f = distance / (distance - eye.z);
        return Point{ox + scale * eye.x * f, oy - scale * eye.y * f, 1 / (distance - eye.z)};
    };

    first = std::min(first, mesh.triangles.size());
    const size_t total = std::min(count, mesh.triangles.size() - first);
    const size_t faceCount = std::min(total, faceBudget);
    for (size_t i = 0; i < faceCount && pixelBudget > 0; ++i) {
        const size_t faceIndex = first + size_t(uint64_t(i) * total / faceCount);
        const auto& face = mesh.triangles[faceIndex];
        const Point ea = toEye(face.a), eb = toEye(face.b), ec = toEye(face.c);
        if (camera.perspective && distance - std::max({ea.z, eb.z, ec.z}) < nearest) continue;
        const Point a = project(ea), b = project(eb), c = project(ec);
        const float area = Edge(a, b, c.x, c.y);
        if (std::abs(area) < 0.0001f) continue;
        const int left = std::max(0, int(std::floor(std::min({a.x, b.x, c.x}))));
        const int top = std::max(0, int(std::floor(std::min({a.y, b.y, c.y}))));
        const int right = std::min(width - 1, int(std::ceil(std::max({a.x, b.x, c.x}))));
        const int bottom = std::min(height - 1, int(std::ceil(std::max({a.y, b.y, c.y}))));
        if (left > right || top > bottom) continue;
        // Lambert from the key light in eye space, two-sided.
        const auto normal = Cross(Subtract(eb, ea), Subtract(ec, ea));
        const double magnitude = std::sqrt(double(normal.x) * normal.x + double(normal.y) * normal.y +
                                           double(normal.z) * normal.z);
        if (magnitude <= 0) continue;
        const float light = float(0.38 + 0.62 * std::clamp(std::abs(
            (0.32 * normal.x + 0.53 * normal.y + 0.78 * normal.z) / magnitude), 0.0, 1.0));
        const uint32_t model = ShadeColor(palette.model);
        std::array<uint32_t, 3> colors{model, model, model};
        if (!mesh.colors.empty()) {
            for (size_t corner = 0; corner < colors.size(); ++corner)
                if (const auto color = mesh.colors[faceIndex][corner]) colors[corner] = ShadeColor(color & 0xffffff);
        }
        const bool gradient = colors[0] != colors[1] || colors[0] != colors[2];
        const auto lit = [&](float r, float g, float b) {
            return opaque | (uint32_t(r * light) << 16) | (uint32_t(g * light) << 8) | uint32_t(b * light);
        };
        const uint32_t flat = lit(GetRValue(colors[0]), GetGValue(colors[0]), GetBValue(colors[0]));
        // Only the pixels between the triangle's edges are visited on each row, and only those count
        // against the budget. Flat faces are often split into long, thin triangles that cross the
        // whole model: their bounding boxes would use up the budget and leave the picture unfinished.
        const float highest = std::min({a.y, b.y, c.y}), lowest = std::max({a.y, b.y, c.y});
        uint64_t work = 0;
        for (int y = top; y <= bottom; ++y) {
            const float row = std::clamp(y + 0.5f, highest, lowest);
            float from = std::numeric_limits<float>::infinity(), to = -from;
            const auto cross = [&](const Point& p, const Point& q) {
                if (row < std::min(p.y, q.y) || row > std::max(p.y, q.y)) return;
                const float x = p.y == q.y ? p.x : p.x + (q.x - p.x) * ((row - p.y) / (q.y - p.y));
                from = std::min(from, x);
                to = std::max(to, x);
            };
            cross(a, b);
            cross(b, c);
            cross(c, a);
            // One pixel of margin for rounding; the test below decides each pixel.
            const int rowLeft = int(std::max(float(left), std::floor(from) - 1));
            const int rowRight = int(std::min(float(right), std::ceil(to) + 1));
            work += uint64_t(std::max(0, rowRight - rowLeft + 1)) + 1;
            for (int x = rowLeft; x <= rowRight; ++x) {
                const float u = Edge(b, c, x + 0.5f, y + 0.5f) / area;
                const float v = Edge(c, a, x + 0.5f, y + 0.5f) / area;
                const float w = 1 - u - v;
                if (u < 0 || v < 0 || w < 0) continue;
                const float z = u * a.z + v * b.z + w * c.z;
                const size_t offset = size_t(y) * width + x;
                if (z <= depth[offset]) continue;
                depth[offset] = z;
                frame.pixels[offset] = gradient
                    ? lit(u * GetRValue(colors[0]) + v * GetRValue(colors[1]) + w * GetRValue(colors[2]),
                          u * GetGValue(colors[0]) + v * GetGValue(colors[1]) + w * GetGValue(colors[2]),
                          u * GetBValue(colors[0]) + v * GetBValue(colors[1]) + w * GetBValue(colors[2]))
                    : flat;
            }
        }
        pixelBudget -= std::min(pixelBudget, work);
    }
    return frame;
}

View FitView(const Mesh& mesh, View view, double fill) {
    if (mesh.triangles.empty()) return view;
    const double cy = std::cos(view.yaw), sy = std::sin(view.yaw);
    const double cp = std::cos(view.pitch), sp = std::sin(view.pitch);
    const double inf = std::numeric_limits<double>::infinity();
    double left = inf, right = -inf, low = inf, high = -inf;
    for (const auto& t : mesh.triangles) {
        for (const Point& p : {t.a, t.b, t.c}) {
            const double across = cy * p.x - sy * p.y;
            const double up = sp * (sy * p.x + cy * p.y) + cp * p.z;
            left = std::min(left, across);
            right = std::max(right, across);
            low = std::min(low, up);
            high = std::max(high, up);
        }
    }
    const double extent = std::max({right - left, high - low, 1e-9});
    // Render maps one model unit to 0.89 * side * zoom pixels.
    view.zoom = fill / (0.89 * extent);
    const double unit = 0.89 * view.zoom;
    view.panX = -unit * (left + right) * 0.5;
    view.panY = unit * (low + high) * 0.5;
    return view;
}

Frame Downsample(const Frame& frame, int factor) {
    if (factor <= 1) return frame;
    Frame out{frame.width / factor, frame.height / factor, {}};
    out.pixels.resize(size_t(out.width) * out.height);
    const uint32_t samples = uint32_t(factor * factor);
    for (int y = 0; y < out.height; ++y) {
        for (int x = 0; x < out.width; ++x) {
            uint32_t sum[4]{};
            for (int dy = 0; dy < factor; ++dy) {
                const uint32_t* row = frame.pixels.data() + size_t(y * factor + dy) * frame.width + size_t(x) * factor;
                for (int dx = 0; dx < factor; ++dx) {
                    for (int c = 0; c < 4; ++c) sum[c] += (row[dx] >> (8 * c)) & 0xFF;
                }
            }
            uint32_t pixel = 0;
            for (int c = 0; c < 4; ++c) pixel |= ((sum[c] + samples / 2) / samples) << (8 * c);
            out.pixels[size_t(y) * out.width + x] = pixel;
        }
    }
    return out;
}

}
