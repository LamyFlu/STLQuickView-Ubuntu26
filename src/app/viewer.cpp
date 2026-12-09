// STL Quick View for Ubuntu: a GTK 4 / libadwaita window around the shared model code.
// The 3D view is a GtkGLArea (OpenGL 3.3 core); without OpenGL the CPU renderer is used.

#include "../core/formats.h"
#include "../core/render.h"
#include "../core/strings.h"
#include "gl_renderer.h"
#include "settings.h"
#include "version.h"

#include <adwaita.h>
#include <gtk/gtk.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {
constexpr double Pi = 3.141592653589793, HalfTurn = Pi, QuarterTurn = Pi / 2, FullTurn = 2 * Pi;
constexpr char AppId[] = "io.github.lamyflu.StlQuickView";

struct Unit { unsigned menu; const wchar_t* suffix; };
constexpr Unit Units[] = {
    {IDS_UNIT_MM, L" mm"}, {IDS_UNIT_CM, L" cm"}, {IDS_UNIT_M, L" m"}, {IDS_UNIT_IN, L" in"}, {IDS_UNIT_NONE, L""}};

// Loading file colours automatically is set per format (off until switched on).
constexpr const char* ColorFormats[] = {"3MF", "STL", "OBJ", "PLY"};
constexpr const char* AutoColorSettings[] = {"AutoLoad3mfColors", "AutoLoadStlColors", "AutoLoadObjColors",
                                             "AutoLoadPlyColors"};

int ColorFormat(const std::string& path) {
    std::string extension = std::filesystem::path(path).extension().string();
    for (auto& c : extension) c = char(std::toupper(static_cast<unsigned char>(c)));
    for (int i = 0; i < int(std::size(ColorFormats)); ++i)
        if (extension == std::string(".") + ColorFormats[i]) return i;
    return -1;
}

// Text drawn on the 3D view, which may be lighter or darker than the chrome (custom background).
constexpr COLORREF PaperOnDark = RGB(236, 239, 242), PencilOnDark = RGB(150, 160, 172);
constexpr COLORREF InkOnLight = RGB(27, 32, 39), PencilOnLight = RGB(94, 104, 116);
constexpr COLORREF Amber = RGB(255, 181, 71), DeepAmber = RGB(166, 96, 0);

std::string U8(const std::wstring& text) { return lang::Narrow(text); }
std::string T(unsigned id, std::initializer_list<std::wstring_view> args = {}) { return lang::Utf8(id, args); }

std::string Hex(COLORREF c) {
    char text[8];
    std::snprintf(text, sizeof(text), "#%02x%02x%02x", GetRValue(c), GetGValue(c), GetBValue(c));
    return text;
}

void SetSource(cairo_t* cr, COLORREF c, double alpha = 1) {
    cairo_set_source_rgba(cr, GetRValue(c) / 255.0, GetGValue(c) / 255.0, GetBValue(c) / 255.0, alpha);
}

GdkRGBA ToRgba(COLORREF c) {
    return {float(GetRValue(c) / 255.0), float(GetGValue(c) / 255.0), float(GetBValue(c) / 255.0), 1.f};
}

COLORREF FromRgba(const GdkRGBA& c) {
    const auto channel = [](float v) { return int(std::lround(std::clamp(v, 0.f, 1.f) * 255)); };
    return RGB(channel(c.red), channel(c.green), channel(c.blue));
}

std::wstring Grouped(uint64_t value) {
    std::wstring text = std::to_wstring(value);
    for (int i = int(text.size()) - 3; i > 0; i -= 3) text.insert(size_t(i), 1, L',');
    return text;
}

struct LoadResult {
    std::atomic<bool> ready{};
    model::Model model;
    std::vector<render::Vertex> vertices;
    std::wstring error;
    bool tooLarge{}, recolor{}, colorsRequested{};
    uint64_t faces{}, bytes{};
};

struct App {
    GtkApplication* application{};
    GtkWidget *window{}, *title{}, *open{}, *reset{}, *settingsButton{};
    GtkWidget *overlay{}, *gl{}, *cpu{}, *hud{}, *cube{}, *cubeMenu{}, *status{};
    // Parts panel.
    GtkWidget *panel{}, *slicedBox{}, *colorBox{}, *colorDot{}, *colorStatus{}, *loadColor{}, *partsDivider{},
        *partsHeader{}, *partsScroll{}, *partsList{};
    bool fillingParts{};
    render::GlRenderer renderer;
    bool glReady{}, glFailed{};
    bool gpuModel{};                   // the current model lives on the GPU
    std::vector<render::Vertex> pendingVertices;   // waiting for the GL context
    stl::Mesh mesh;                    // triangles are freed once the GPU owns the geometry
    size_t faces{};
    std::vector<model::Part> partList;
    int selectedPart = -1;             // -1 shows every part
    bool hasColor{}, colorsLoaded{}, colorsRequested{}, colorError{}, sliced{};
    std::array<bool, 4> autoColors{};
    std::wstring format, fileUnit, message;
    stl::View view;
    COLORREF background = stl::Palette{}.background, modelColor = stl::Palette{}.model;
    int themeMode = stl::ThemeAuto;
    COLORREF customBackground = stl::Palette{}.background;
    std::string path, filename, queued;
    uint64_t oversizeFaces{}, oversizeBytes{};
    bool keepView{}, extendedLoad{}, confirmPending{}, closing{};
    std::shared_ptr<LoadResult> loading;
    double lastX{}, lastY{};
    guint dragButton{};
    bool showAxes = true, showGrid = true, perspective = true;
    int unit = 0;
    stl::View animFrom, animTo;
    gint64 animStart{};
    guint animTick{};
    int hoverFace = -1;
    GtkCssProvider* css{};
    // Settings dialog rows that change while it is open.
    GtkWidget *settingsDialog{}, *unitRow{}, *themeRow{}, *backgroundButton{}, *modelButton{}, *languageRow{},
        *rendererRow{};
    bool updatingSettings{};
};

void Refresh(App& app);
void LayoutParts(App& app);
void UpdateStatus(App& app);
void UpdateSettings(App& app);
void ApplyTheme(App& app);
void AttachInput(App& app, GtkWidget* widget);

// ---- Units and grid --------------------------------------------------------------------------

enum class UnitKind { Metric, Inch, Foot };

std::wstring UnitSuffix(const App& app) { return !app.fileUnit.empty() ? app.fileUnit : Units[app.unit].suffix; }

UnitKind EffectiveUnit(const App& app) {
    const std::wstring suffix = UnitSuffix(app);
    if (suffix == L" in") return UnitKind::Inch;
    if (suffix == L" ft") return UnitKind::Foot;
    return UnitKind::Metric;
}

struct GridSpacing { double step; int major; };

GridSpacing MetricGrid(double raw) {
    const double magnitude = std::pow(10.0, std::floor(std::log10(raw)));
    if (raw <= magnitude) return {magnitude, 5};
    if (raw <= 2 * magnitude) return {2 * magnitude, 5};
    if (raw <= 5 * magnitude) return {5 * magnitude, 2};
    return {10 * magnitude, 5};
}

GridSpacing NiceGrid(double raw, UnitKind kind) {
    if (!(raw > 0)) return {1, 5};
    if (kind == UnitKind::Inch) {
        static constexpr double steps[] = {1.0 / 64, 1.0 / 32, 1.0 / 16, 1.0 / 8, 1.0 / 4, 1.0 / 2,
                                           1, 2, 3, 6, 12, 24, 36, 60, 120, 240, 600, 1200};
        for (const double step : steps) {
            if (step < raw) continue;
            const int major = step < 1 ? int(std::lround(1 / step)) : step < 12 ? int(std::lround(12 / step)) : 5;
            return {step, std::max(2, major)};
        }
        return {MetricGrid(raw / 12).step * 12, 5};
    }
    if (kind == UnitKind::Foot) {
        static constexpr double steps[] = {1.0 / 12, 1.0 / 6, 1.0 / 4, 1.0 / 2, 1, 2, 5, 10, 20, 50, 100};
        for (const double step : steps)
            if (step >= raw) return {step, step < 1 ? std::max(2, int(std::lround(1 / step))) : 5};
    }
    return MetricGrid(raw);
}

std::wstring FormatLength(double value, UnitKind kind) {
    if (kind == UnitKind::Inch && value < 1) {
        for (int denominator = 2; denominator <= 64; denominator *= 2) {
            const double numerator = value * denominator;
            if (std::abs(numerator - std::round(numerator)) < 1e-9)
                return std::to_wstring(std::lround(numerator)) + L"/" + std::to_wstring(denominator);
        }
    }
    char text[32];
    std::snprintf(text, sizeof(text), "%.5g", value);
    return lang::Widen(text);
}

struct ShownFrame {
    double center[3], size[3], diameter;
    stl::Point offset;
    float scale;
};

// The whole model, or the selected part shown on its own (centred and rescaled).
ShownFrame Shown(const App& app) {
    const auto& m = app.mesh;
    ShownFrame f{{m.center[0], m.center[1], m.center[2]}, {m.width, m.depth, m.height}, m.diameter, {}, 1};
    if (app.selectedPart < 0 || size_t(app.selectedPart) >= app.partList.size()) return f;
    const auto& part = app.partList[size_t(app.selectedPart)];
    const double mid[3] = {(part.min.x + part.max.x) * 0.5, (part.min.y + part.max.y) * 0.5,
                           (part.min.z + part.max.z) * 0.5};
    const double dx = part.max.x - part.min.x, dy = part.max.y - part.min.y, dz = part.max.z - part.min.z;
    const double length = std::max(std::sqrt(dx * dx + dy * dy + dz * dz), 1e-9);
    for (int i = 0; i < 3; ++i) {
        f.center[i] = m.center[i] + mid[i] * m.diameter;
        f.size[i] = part.size[i];
    }
    f.diameter = length * m.diameter;
    f.offset = {float(mid[0]), float(mid[1]), float(mid[2])};
    f.scale = float(1 / length);
    return f;
}

GridSpacing GridFor(const App& app) {
    if (!app.showGrid || app.faces == 0) return {0, 5};
    const auto f = Shown(app);
    return NiceGrid(std::max({f.size[0], f.size[1], f.diameter * 0.2}) * 1.6 / 12, EffectiveUnit(app));
}

render::Scene BuildScene(const App& app, int width, int height) {
    render::Scene scene;
    scene.view = app.view;
    scene.perspective = app.perspective;
    scene.width = width;
    scene.height = height;
    scene.background = app.background;
    scene.model = app.modelColor;
    scene.modelColors = app.colorsLoaded;
    if (app.selectedPart >= 0 && size_t(app.selectedPart) < app.partList.size()) {
        const auto& part = app.partList[size_t(app.selectedPart)];
        scene.first = uint32_t(part.first * 3);
        scene.count = uint32_t(part.count * 3);
    }
    const auto& m = app.mesh;
    const auto shown = Shown(app);
    scene.offset = shown.offset;
    scene.scale = shown.scale;
    if (const auto grid = GridFor(app); grid.step > 0) {
        const double step = grid.step;
        const double half = std::max({shown.size[0], shown.size[1], shown.diameter * 0.2}) * 0.8;
        const long long x0 = std::llround(std::floor((shown.center[0] - half) / step));
        const long long x1 = std::llround(std::ceil((shown.center[0] + half) / step));
        const long long y0 = std::llround(std::floor((shown.center[1] - half) / step));
        const long long y1 = std::llround(std::ceil((shown.center[1] + half) / step));
        const double floorZ = shown.center[2] - shown.size[2] / 2 - shown.diameter * 0.002;
        const float tone = stl::IsDarkColor(app.background) ? 1.f : 0.f;
        const auto line = [&](double ax, double ay, double bx, double by, long long index) {
            const float alpha = index % grid.major == 0 ? 0.20f : 0.08f;
            const auto a = m.ToModel(ax, ay, floorZ), b = m.ToModel(bx, by, floorZ);
            scene.grid.push_back({a.x, a.y, a.z, tone, tone, tone, alpha});
            scene.grid.push_back({b.x, b.y, b.z, tone, tone, tone, alpha});
        };
        for (long long i = x0; i <= x1; ++i) line(double(i) * step, double(y0) * step, double(i) * step, double(y1) * step, i);
        for (long long i = y0; i <= y1; ++i) line(double(x0) * step, double(i) * step, double(x1) * step, double(i) * step, i);
    }
    scene.axes = app.showAxes;
    scene.axisLength = 0.42f / shown.scale;
    scene.origin = m.ToModel(0, 0, 0);
    const stl::Point o{(scene.origin.x - shown.offset.x) * shown.scale, (scene.origin.y - shown.offset.y) * shown.scale,
                       (scene.origin.z - shown.offset.z) * shown.scale};
    if (std::sqrt(o.x * o.x + o.y * o.y + o.z * o.z) > 0.9f)
        scene.origin = m.ToModel(shown.center[0] - shown.size[0] / 2, shown.center[1] - shown.size[1] / 2,
                                 shown.center[2] - shown.size[2] / 2);
    return scene;
}

// ---- Loading -----------------------------------------------------------------------------------

std::vector<render::Vertex> BuildVertices(const stl::Mesh& mesh, COLORREF fallback) {
    std::vector<render::Vertex> vertices(mesh.triangles.size() * 3);
    render::Vertex* out = vertices.data();
    for (size_t i = 0; i < mesh.triangles.size(); ++i) {
        const auto& t = mesh.triangles[i];
        const float ax = t.b.x - t.a.x, ay = t.b.y - t.a.y, az = t.b.z - t.a.z;
        const float bx = t.c.x - t.a.x, by = t.c.y - t.a.y, bz = t.c.z - t.a.z;
        const float nx = ay * bz - az * by, ny = az * bx - ax * bz, nz = ax * by - ay * bx;
        const float length = std::sqrt(nx * nx + ny * ny + nz * nz);
        const stl::Point n = length > 0 ? stl::Point{nx / length, ny / length, nz / length} : stl::Point{0, 0, 1};
        std::array<uint32_t, 3> colors{};
        if (!mesh.colors.empty()) colors = mesh.colors[i];
        *out++ = {t.a, n, colors[0] ? stl::ShadeColor(colors[0]) : fallback};
        *out++ = {t.b, n, colors[1] ? stl::ShadeColor(colors[1]) : fallback};
        *out++ = {t.c, n, colors[2] ? stl::ShadeColor(colors[2]) : fallback};
    }
    return vertices;
}

uint64_t AvailableMemory() {
    std::ifstream meminfo("/proc/meminfo");
    std::string key;
    uint64_t value{};
    std::string unit;
    while (meminfo >> key >> value >> unit)
        if (key == "MemAvailable:") return value * 1024;
    return 0;
}

std::wstring OversizeMessage(uint64_t faces, uint64_t bytes) {
    const auto gigabytes = [](uint64_t value) {
        char text[32];
        std::snprintf(text, sizeof(text), "%.1f", double(value) / 1073741824.0);
        return lang::Widen(text);
    };
    std::wstring text;
    if (faces) text = lang::Text(IDS_OVERSIZE_FACES, {Grouped(faces)});
    else if (bytes > stl::MaxBytes) text = lang::Text(IDS_OVERSIZE_BYTES, {Grouped(bytes >> 20)});
    else text = lang::Text(IDS_OVERSIZE);
    const uint64_t estimate = faces ? faces * 200 : bytes ? bytes * 4 : 0;
    if (estimate) {
        text += lang::Text(IDS_OVERSIZE_ESTIMATE, {gigabytes(estimate)});
        const uint64_t available = AvailableMemory();
        if (available && estimate > available) text += lang::Text(IDS_OVERSIZE_AVAILABLE, {gigabytes(available)});
        text += lang::Text(IDS_OVERSIZE_END);
    }
    return text + lang::Text(IDS_OVERSIZE_QUESTION);
}

void ReadModel(std::string path, std::shared_ptr<LoadResult> result, bool extended, COLORREF fallback) noexcept {
    try {
        const stl::Limits limits = extended ? stl::ExtendedLimits : stl::Limits{};
        std::error_code ignored;
        const auto size = std::filesystem::file_size(path, ignored);
        if (ignored) throw std::runtime_error(lang::Utf8(IDS_ERR_OPEN));
        if (size > limits.bytes) throw stl::TooLarge(lang::Utf8(IDS_ERR_FILE_TOO_LARGE), 0, size);
        GError* error = nullptr;
        GMappedFile* file = size ? g_mapped_file_new(path.c_str(), FALSE, &error) : nullptr;
        if (error) {
            g_error_free(error);
            throw std::runtime_error(lang::Utf8(IDS_ERR_READ));
        }
        try {
            const std::span<const char> bytes(file ? g_mapped_file_get_contents(file) : nullptr,
                                              file ? g_mapped_file_get_length(file) : 0);
            result->model = model::Load(path, bytes, 0, limits, result->colorsRequested);
        } catch (...) {
            if (file) g_mapped_file_unref(file);
            throw;
        }
        if (file) g_mapped_file_unref(file);
        if (result->model.sliced && result->model.mesh.triangles.empty()) result->error = lang::Text(IDS_ERR_SLICED_ONLY);
        result->vertices = BuildVertices(result->model.mesh, fallback);
    } catch (const stl::TooLarge& error) {
        if (extended) {
            result->error = lang::Text(IDS_ERR_OVER_EXTENDED);
        } else {
            result->tooLarge = true;
            result->faces = error.faces;
            std::error_code ignored;
            result->bytes = std::filesystem::file_size(path, ignored);
        }
    } catch (const std::bad_alloc&) {
        result->error = lang::Text(IDS_ERR_OUT_OF_MEMORY);
    } catch (const std::exception& error) {
        result->error = lang::Widen(error.what());
    }
    result->ready.store(true, std::memory_order_release);
}

void FinishLoad(App& app);
void OpenModel(App& app, std::string path, bool extended = false, bool recolor = false);

void SetTitle(App& app) {
    const std::string product = std::string("STL Quick View ") + STLQV_VERSION_LABEL;
    if (app.filename.empty()) {
        adw_window_title_set_title(ADW_WINDOW_TITLE(app.title), "STL Quick View");
        adw_window_title_set_subtitle(ADW_WINDOW_TITLE(app.title), "");
        gtk_window_set_title(GTK_WINDOW(app.window), product.c_str());
    } else {
        adw_window_title_set_title(ADW_WINDOW_TITLE(app.title), app.filename.c_str());
        adw_window_title_set_subtitle(ADW_WINDOW_TITLE(app.title), "STL Quick View");
        gtk_window_set_title(GTK_WINDOW(app.window), (app.filename + " - " + product).c_str());
    }
}

void OpenModel(App& app, std::string path, bool extended, bool recolor) {
    if (app.loading) {
        app.queued = std::move(path);
        return;
    }
    app.confirmPending = false;
    app.extendedLoad = extended;
    auto result = std::make_shared<LoadResult>();
    result->recolor = recolor;
    const int colorFormat = ColorFormat(path);
    result->colorsRequested = recolor || (colorFormat >= 0 && app.autoColors[size_t(colorFormat)]) ||
                              (app.keepView && app.colorsRequested);
    app.colorError = false;
    if (!recolor) {
        app.filename = std::filesystem::path(path).filename().string();
        app.path = path;
        SetTitle(app);
        app.mesh = {};
        app.faces = 0;
        app.partList.clear();
        app.selectedPart = -1;
        app.hasColor = app.colorsLoaded = app.colorsRequested = app.sliced = false;
        app.gpuModel = false;
        if (app.glReady) {
            gtk_gl_area_make_current(GTK_GL_AREA(app.gl));
            app.renderer.Clear();
        }
        app.message = lang::Text(IDS_LOADING);
    }
    app.loading = result;
    std::thread(ReadModel, std::move(path), result, extended, app.modelColor).detach();
    // Poll for the result on the main loop (cheap, and safe if the window closes first).
    g_timeout_add(15, [](gpointer data) -> gboolean {
        auto* app = static_cast<App*>(data);
        if (app->closing) return G_SOURCE_REMOVE;
        if (!app->loading || !app->loading->ready.load(std::memory_order_acquire)) return G_SOURCE_CONTINUE;
        FinishLoad(*app);
        return G_SOURCE_REMOVE;
    }, &app);
    gtk_widget_set_sensitive(app.reset, FALSE);
    LayoutParts(app);
    Refresh(app);
}

bool UploadPending(App& app) {
    if (!app.glReady || app.pendingVertices.empty()) return false;
    gtk_gl_area_make_current(GTK_GL_AREA(app.gl));
    const bool ok = app.renderer.Upload(app.pendingVertices);
    std::vector<render::Vertex>{}.swap(app.pendingVertices);
    return ok;
}

void ConfirmOversize(App& app);

void FinishLoad(App& app) {
    auto result = std::move(app.loading);
    if (!result) return;
    if (!app.queued.empty()) {
        auto path = std::move(app.queued);
        app.queued.clear();
        app.keepView = false;
        OpenModel(app, std::move(path));
        return;
    }
    if (result->recolor && (result->tooLarge || !result->error.empty())) {
        app.colorError = true;
        LayoutParts(app);
        return;
    }
    if (result->tooLarge) {
        app.oversizeFaces = result->faces;
        app.oversizeBytes = result->bytes;
        app.message = OversizeMessage(result->faces, result->bytes);
        app.confirmPending = true;
        Refresh(app);
        ConfirmOversize(app);
        return;
    }
    auto& loaded = result->model;
    app.mesh = std::move(loaded.mesh);
    app.faces = app.mesh.triangles.size();
    app.partList = std::move(loaded.parts);
    app.hasColor = loaded.hasColor;
    app.colorsLoaded = !app.mesh.colors.empty();
    app.colorsRequested = result->colorsRequested;
    app.sliced = loaded.sliced;
    app.format = loaded.format;
    app.fileUnit = loaded.unit;
    if (!result->recolor || app.selectedPart >= int(app.partList.size())) app.selectedPart = -1;
    app.message = std::move(result->error);
    app.pendingVertices = std::move(result->vertices);
    if (app.faces == 0 || app.glFailed) {
        std::vector<render::Vertex>{}.swap(app.pendingVertices);
    } else if (app.glReady) {
        app.gpuModel = UploadPending(app);
        if (!app.gpuModel) app.message = lang::Text(IDS_ERR_OUT_OF_MEMORY);
    }   // otherwise the upload waits for the OpenGL area to be realized
    // The CPU renderer is the only other reader of the triangles.
    if (app.gpuModel) {
        std::vector<stl::Triangle>{}.swap(app.mesh.triangles);
        std::vector<std::array<uint32_t, 3>>{}.swap(app.mesh.colors);
    }
    if (!app.keepView && !result->recolor) app.view = {};
    app.keepView = false;
    gtk_widget_set_sensitive(app.reset, app.faces > 0);
    LayoutParts(app);
    UpdateSettings(app);
    Refresh(app);
}

void ConfirmOversize(App& app) {
    AdwDialog* dialog = adw_alert_dialog_new(app.filename.c_str(), U8(app.message).c_str());
    adw_alert_dialog_add_responses(ADW_ALERT_DIALOG(dialog), "cancel", T(IDS_CANCEL).c_str(), "load",
                                   T(IDS_CONFIRM_LOAD).c_str(), nullptr);
    adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(dialog), "load", ADW_RESPONSE_SUGGESTED);
    adw_alert_dialog_set_default_response(ADW_ALERT_DIALOG(dialog), "load");
    adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(dialog), "cancel");
    g_signal_connect(dialog, "response", G_CALLBACK(+[](AdwAlertDialog*, const char* response, gpointer data) {
        auto& app = *static_cast<App*>(data);
        if (!app.confirmPending) return;
        app.confirmPending = false;
        if (g_strcmp0(response, "load") == 0) {
            OpenModel(app, app.path, true);
        } else {
            app.message = lang::Text(IDS_LOAD_CANCELLED);
            Refresh(app);
        }
    }), &app);
    adw_dialog_present(dialog, app.window);
}

// ---- Drawing -----------------------------------------------------------------------------------

void Refresh(App& app) {
    if (app.gl) gtk_widget_queue_draw(app.gl);
    if (app.cpu) gtk_widget_queue_draw(app.cpu);
    if (app.hud) gtk_widget_queue_draw(app.hud);
    if (app.cube) gtk_widget_queue_draw(app.cube);
    UpdateStatus(app);
}

void RefreshView(App& app) {
    if (app.gl) gtk_widget_queue_draw(app.gl);
    if (app.cpu) gtk_widget_queue_draw(app.cpu);
    if (app.hud) gtk_widget_queue_draw(app.hud);
    if (app.cube) gtk_widget_queue_draw(app.cube);
}

PangoLayout* Layout(GtkWidget* widget, cairo_t* cr, const std::string& text, double size, PangoWeight weight) {
    PangoLayout* layout = pango_cairo_create_layout(cr);
    PangoFontDescription* font = pango_font_description_copy(
        pango_context_get_font_description(gtk_widget_get_pango_context(widget)));
    pango_font_description_set_absolute_size(font, size * PANGO_SCALE);
    pango_font_description_set_weight(font, weight);
    pango_layout_set_font_description(layout, font);
    pango_font_description_free(font);
    pango_layout_set_text(layout, text.c_str(), -1);
    return layout;
}

void RoundedRect(cairo_t* cr, double x, double y, double w, double h, double r) {
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -Pi / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, Pi / 2);
    cairo_arc(cr, x + r, y + h - r, r, Pi / 2, Pi);
    cairo_arc(cr, x + r, y + r, r, Pi, 3 * Pi / 2);
    cairo_close_path(cr);
}

// Overlay over the 3D view: axis labels, and the empty / loading / error text.
void DrawHud(GtkDrawingArea* area, cairo_t* cr, int width, int height, gpointer data) {
    auto& app = *static_cast<App*>(data);
    const bool dark = stl::IsDarkColor(app.background);
    const bool modelShown = app.gpuModel || (!app.mesh.triangles.empty() && app.cpu);
    if (modelShown) {
        if (!app.gpuModel || !app.showAxes) return;
        const auto scene = BuildScene(app, width, height);
        const auto matrices = render::SceneMatrices(scene);
        float origin[3];
        if (!render::Project(matrices.transform, scene.origin, origin)) return;
        for (int axis = 0; axis < 3; ++axis) {
            stl::Point label = scene.origin;
            (&label.x)[axis] += scene.axisLength * 1.1f;
            float clip[3];
            if (!render::Project(matrices.transform, label, clip)) continue;
            const double x = (clip[0] + 1) * 0.5 * width, y = (1 - clip[1]) * 0.5 * height;
            const auto* c = render::AxisColors[axis];
            PangoLayout* layout = Layout(GTK_WIDGET(area), cr, std::string(1, char(render::AxisNames[axis])), 15,
                                         PANGO_WEIGHT_BOLD);
            int w = 0, h = 0;
            pango_layout_get_pixel_size(layout, &w, &h);
            cairo_move_to(cr, x - w / 2.0, y - h / 2.0);
            cairo_set_source_rgb(cr, c[0], c[1], c[2]);
            pango_cairo_show_layout(cr, layout);
            g_object_unref(layout);
        }
        return;
    }
    const bool idle = app.message.empty() && app.filename.empty();
    if (idle) {
        // Nothing open: a dashed build plate with a faint grid is the place to drop a file.
        const double plateW = std::min(width - 64.0, 520.0), plateH = std::min(height - 48.0, 250.0);
        if (plateW > 160 && plateH > 110) {
            const double x = (width - plateW) / 2, y = (height - plateH) / 2;
            const double tone = dark ? 1 : 0;
            RoundedRect(cr, x, y, plateW, plateH, 12);
            cairo_set_source_rgba(cr, tone, tone, tone, dark ? 10 / 255.0 : 12 / 255.0);
            cairo_fill_preserve(cr);
            cairo_save(cr);
            cairo_clip_preserve(cr);
            cairo_set_source_rgba(cr, tone, tone, tone, dark ? 16 / 255.0 : 20 / 255.0);
            cairo_set_line_width(cr, 1);
            const double step = 26;
            for (double gx = x + std::fmod(plateW / 2, step); gx < x + plateW; gx += step) {
                cairo_move_to(cr, std::floor(gx) + 0.5, y);
                cairo_line_to(cr, std::floor(gx) + 0.5, y + plateH);
            }
            for (double gy = y + std::fmod(plateH / 2, step); gy < y + plateH; gy += step) {
                cairo_move_to(cr, x, std::floor(gy) + 0.5);
                cairo_line_to(cr, x + plateW, std::floor(gy) + 0.5);
            }
            cairo_stroke(cr);
            cairo_restore(cr);
            RoundedRect(cr, x, y, plateW, plateH, 12);
            const double dashes[] = {6, 4.5};
            cairo_set_dash(cr, dashes, 2, 0);
            cairo_set_line_width(cr, 1.5);
            cairo_set_source_rgba(cr, tone, tone, tone, dark ? 110 / 255.0 : 120 / 255.0);
            cairo_stroke(cr);
            cairo_set_dash(cr, nullptr, 0, 0);
        }
    }
    const double center = height / 2.0;
    const std::string heading = idle ? T(IDS_DROP_HINT) : app.filename;
    const std::string detail = idle ? T(IDS_DROP_DETAIL) : U8(app.message);
    PangoLayout* title = Layout(GTK_WIDGET(area), cr, heading, 20, PANGO_WEIGHT_SEMIBOLD);
    pango_layout_set_width(title, (width - 48) * PANGO_SCALE);
    pango_layout_set_ellipsize(title, PANGO_ELLIPSIZE_END);
    pango_layout_set_alignment(title, PANGO_ALIGN_CENTER);
    int tw = 0, th = 0;
    pango_layout_get_pixel_size(title, &tw, &th);
    cairo_move_to(cr, 24, center - 24 - th / 2.0);
    SetSource(cr, dark ? PaperOnDark : InkOnLight);
    pango_cairo_show_layout(cr, title);
    g_object_unref(title);
    PangoLayout* body = Layout(GTK_WIDGET(area), cr, detail, 13.5, PANGO_WEIGHT_NORMAL);
    pango_layout_set_width(body, std::max(1, width - 48) * PANGO_SCALE);
    pango_layout_set_wrap(body, PANGO_WRAP_WORD_CHAR);
    pango_layout_set_alignment(body, PANGO_ALIGN_CENTER);
    cairo_move_to(cr, 24, center + 15);
    SetSource(cr, dark ? PencilOnDark : PencilOnLight);
    pango_cairo_show_layout(cr, body);
    g_object_unref(body);
}

// CPU renderer, used only when OpenGL is unavailable.
void DrawCpu(GtkDrawingArea*, cairo_t* cr, int width, int height, gpointer data) {
    auto& app = *static_cast<App*>(data);
    SetSource(cr, app.background);
    cairo_paint(cr);
    if (app.mesh.triangles.empty() || width <= 0 || height <= 0) return;
    const double shrink = std::min(1.0, 900.0 / std::max(width, height));
    size_t first = 0, count = SIZE_MAX;
    if (app.selectedPart >= 0 && size_t(app.selectedPart) < app.partList.size()) {
        first = app.partList[size_t(app.selectedPart)].first;
        count = app.partList[size_t(app.selectedPart)].count;
    }
    const int frameWidth = std::max(1, int(width * shrink)), frameHeight = std::max(1, int(height * shrink));
    const auto shown = Shown(app);
    const auto frame = stl::Render(app.mesh, frameWidth, frameHeight, app.view, 100'000, 30'000'000,
                                   {app.background, app.modelColor}, false, first, count,
                                   {app.perspective, shown.offset, shown.scale});
    cairo_surface_t* image = cairo_image_surface_create_for_data(
        reinterpret_cast<unsigned char*>(const_cast<uint32_t*>(frame.pixels.data())), CAIRO_FORMAT_RGB24, frame.width,
        frame.height, frame.width * 4);
    cairo_scale(cr, double(width) / frame.width, double(height) / frame.height);
    cairo_set_source_surface(cr, image, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
    cairo_paint(cr);
    cairo_surface_destroy(image);
}

// ---- OpenGL area ---------------------------------------------------------------------------------

void UseCpuRenderer(App& app) {
    if (app.cpu) return;
    app.glFailed = true;
    std::vector<render::Vertex>{}.swap(app.pendingVertices);
    app.cpu = gtk_drawing_area_new();
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(app.cpu), DrawCpu, &app, nullptr);
    gtk_widget_set_hexpand(app.cpu, TRUE);
    gtk_widget_set_vexpand(app.cpu, TRUE);
    gtk_widget_set_visible(app.gl, FALSE);
    gtk_overlay_set_child(GTK_OVERLAY(app.overlay), app.cpu);
}

void OnGlRealize(GtkGLArea* area, gpointer data) {
    auto& app = *static_cast<App*>(data);
    gtk_gl_area_make_current(area);
    if (gtk_gl_area_get_error(area) || !app.renderer.Init()) {
        g_debug("OpenGL unavailable, using the CPU renderer");
        app.glReady = false;
        g_idle_add([](gpointer data) -> gboolean {
            auto& app = *static_cast<App*>(data);
            UseCpuRenderer(app);
            AttachInput(app, app.cpu);
            Refresh(app);
            UpdateSettings(app);
            return G_SOURCE_REMOVE;
        }, &app);
        return;
    }
    app.glReady = true;
    g_debug("renderer: %s", app.renderer.Name().c_str());
    if (!app.pendingVertices.empty()) {
        app.gpuModel = UploadPending(app);
        if (app.gpuModel) {
            std::vector<stl::Triangle>{}.swap(app.mesh.triangles);
            std::vector<std::array<uint32_t, 3>>{}.swap(app.mesh.colors);
        }
        g_idle_add([](gpointer data) -> gboolean { Refresh(*static_cast<App*>(data)); return G_SOURCE_REMOVE; }, &app);
    }
}

void OnGlUnrealize(GtkGLArea* area, gpointer data) {
    auto& app = *static_cast<App*>(data);
    if (!app.glReady) return;
    gtk_gl_area_make_current(area);
    app.renderer.Release();
    app.glReady = false;
    app.gpuModel = false;
}

gboolean OnGlRender(GtkGLArea* area, GdkGLContext*, gpointer data) {
    auto& app = *static_cast<App*>(data);
    if (!app.glReady) return TRUE;
    const int scale = gtk_widget_get_scale_factor(GTK_WIDGET(area));
    const int width = gtk_widget_get_width(GTK_WIDGET(area)) * scale;
    const int height = gtk_widget_get_height(GTK_WIDGET(area)) * scale;
    if (!app.gpuModel || !app.renderer.HasModel()) {
        app.renderer.DrawEmpty(app.background);
        return TRUE;
    }
    float labels[3][2];
    app.renderer.Draw(BuildScene(app, width, height), width, height, float(scale), labels);
    return TRUE;
}

// ---- Camera --------------------------------------------------------------------------------------

void StopAnimation(App& app) {
    if (app.animTick) gtk_widget_remove_tick_callback(app.window, app.animTick);
    app.animTick = 0;
}

void AnimateTo(App& app, stl::View target) {
    StopAnimation(app);
    app.animFrom = app.view;
    target.yaw = app.view.yaw + std::remainder(target.yaw - app.view.yaw, FullTurn);
    target.pitch = app.view.pitch + std::remainder(target.pitch - app.view.pitch, FullTurn);
    app.animTo = target;
    app.animStart = g_get_monotonic_time();
    app.animTick = gtk_widget_add_tick_callback(app.window, [](GtkWidget*, GdkFrameClock*, gpointer data) -> gboolean {
        auto& app = *static_cast<App*>(data);
        const double t = std::min(1.0, double(g_get_monotonic_time() - app.animStart) / 280000.0);
        const double e = 1 - std::pow(1 - t, 3);
        const auto mix = [e](double a, double b) { return a + (b - a) * e; };
        const auto& a = app.animFrom;
        const auto& b = app.animTo;
        app.view = {mix(a.yaw, b.yaw), mix(a.pitch, b.pitch), std::exp(mix(std::log(a.zoom), std::log(b.zoom))),
                    mix(a.panX, b.panX), mix(a.panY, b.panY)};
        RefreshView(app);
        if (t < 1) return G_SOURCE_CONTINUE;
        app.view.yaw = std::remainder(b.yaw, FullTurn);
        app.view.pitch = std::remainder(b.pitch, FullTurn);
        app.animTick = 0;
        return G_SOURCE_REMOVE;
    }, &app, nullptr);
}

void ResetView(App& app) {
    if (app.faces > 0) AnimateTo(app, {});
}

void Toggle(App& app, bool& flag, const char* key) {
    flag = !flag;
    settings::Write(key, flag);
    Refresh(app);
    UpdateSettings(app);
}

void AttachInput(App& app, GtkWidget* widget) {
    GtkGesture* drag = gtk_gesture_drag_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(drag), 0);
    g_signal_connect(drag, "drag-begin", G_CALLBACK(+[](GtkGestureDrag* gesture, double, double, gpointer data) {
        auto& app = *static_cast<App*>(data);
        app.dragButton = app.faces > 0 ? gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(gesture)) : 0;
        app.lastX = app.lastY = 0;
    }), &app);
    g_signal_connect(drag, "drag-update", G_CALLBACK(+[](GtkGestureDrag* gesture, double x, double y, gpointer data) {
        auto& app = *static_cast<App*>(data);
        if (!app.dragButton) return;
        const double dx = x - app.lastX;
        const double dy = y - app.lastY;
        app.lastX = x;
        app.lastY = y;
        StopAnimation(app);
        if (app.dragButton == GDK_BUTTON_PRIMARY) {
            // Free orbit: pitch may go over the top; once upside down, horizontal dragging is
            // mirrored so the model still follows the pointer.
            const double turn = std::cos(app.view.pitch) < 0 ? -dx : dx;
            app.view.yaw = std::remainder(app.view.yaw + turn * 0.009, FullTurn);
            app.view.pitch = std::remainder(app.view.pitch + dy * 0.009, FullTurn);
        } else {
            GtkWidget* widget = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture));
            app.view.panX = std::clamp(app.view.panX + dx / std::max(1, gtk_widget_get_width(widget)), -50.0, 50.0);
            app.view.panY = std::clamp(app.view.panY + dy / std::max(1, gtk_widget_get_height(widget)), -50.0, 50.0);
        }
        RefreshView(app);
    }), &app);
    gtk_widget_add_controller(widget, GTK_EVENT_CONTROLLER(drag));

    GtkGesture* click = gtk_gesture_click_new();
    g_signal_connect(click, "pressed", G_CALLBACK(+[](GtkGestureClick*, int presses, double, double, gpointer data) {
        if (presses == 2) ResetView(*static_cast<App*>(data));
    }), &app);
    gtk_widget_add_controller(widget, GTK_EVENT_CONTROLLER(click));

    GtkEventController* scroll = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
    g_signal_connect(scroll, "scroll", G_CALLBACK(+[](GtkEventControllerScroll*, double, double dy, gpointer data) -> gboolean {
        auto& app = *static_cast<App*>(data);
        if (app.faces == 0) return FALSE;
        StopAnimation(app);
        app.view.zoom = std::clamp(app.view.zoom * std::pow(1.15, -dy), 0.05, 100.0);
        RefreshView(app);
        return TRUE;
    }), &app);
    gtk_widget_add_controller(widget, scroll);
}

// ---- View cube -----------------------------------------------------------------------------------

struct CubeFace {
    unsigned label;
    int axis, sign;
    double yaw, pitch;
    double right[3], up[3];
};
constexpr CubeFace Faces[] = {
    {IDS_FACE_FRONT, 1, -1, 0, 0, {1, 0, 0}, {0, 0, 1}},
    {IDS_FACE_BACK, 1, 1, HalfTurn, 0, {-1, 0, 0}, {0, 0, 1}},
    {IDS_FACE_RIGHT, 0, 1, -QuarterTurn, 0, {0, 1, 0}, {0, 0, 1}},
    {IDS_FACE_LEFT, 0, -1, QuarterTurn, 0, {0, -1, 0}, {0, 0, 1}},
    {IDS_FACE_TOP, 2, 1, 0, QuarterTurn, {1, 0, 0}, {0, 1, 0}},
    {IDS_FACE_BOTTOM, 2, -1, 0, -QuarterTurn, {1, 0, 0}, {0, -1, 0}}};

struct Vec2 { double x, y; };

struct CubeProjection {
    double cy, sy, cp, sp, center, radius;
    CubeProjection(const stl::View& view, double size)
        : cy(std::cos(view.yaw)), sy(std::sin(view.yaw)), cp(std::cos(view.pitch)), sp(std::sin(view.pitch)),
          center(size * 0.5), radius(size * 0.25) {}
    Vec2 Vector(const double v[3]) const {
        const double away = sy * v[0] + cy * v[1];
        return {radius * (cy * v[0] - sy * v[1]), -radius * (sp * away + cp * v[2])};
    }
    Vec2 Point(const double v[3]) const {
        const auto p = Vector(v);
        return {center + p.x, center + p.y};
    }
    double Facing(const CubeFace& face) const {
        const double toward[] = {-cp * sy, -cp * cy, sp};
        return toward[face.axis] * face.sign;
    }
    void Corners(const CubeFace& face, Vec2 out[4]) const {
        constexpr int corners[][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
        for (int i = 0; i < 4; ++i) {
            double coord[3]{};
            coord[face.axis] = face.sign;
            coord[(face.axis + 1) % 3] = corners[i][0];
            coord[(face.axis + 2) % 3] = corners[i][1];
            out[i] = Point(coord);
        }
    }
};

bool Inside(const Vec2 polygon[4], double x, double y) {
    bool inside = false;
    for (int i = 0, j = 3; i < 4; j = i++) {
        if ((polygon[i].y > y) != (polygon[j].y > y) &&
            x < (polygon[j].x - polygon[i].x) * (y - polygon[i].y) / (polygon[j].y - polygon[i].y) + polygon[i].x)
            inside = !inside;
    }
    return inside;
}

int CubeFaceAt(const App& app, double x, double y) {
    const CubeProjection projection(app.view, gtk_widget_get_width(app.cube));
    for (int i = 0; i < int(std::size(Faces)); ++i) {
        if (projection.Facing(Faces[i]) <= 0.001) continue;
        Vec2 corners[4];
        projection.Corners(Faces[i], corners);
        if (Inside(corners, x, y)) return i;
    }
    return -1;
}

void PickFace(App& app, const CubeFace& face) {
    if (app.faces > 0) AnimateTo(app, {face.yaw, face.pitch, app.view.zoom, 0, 0});
}

void DrawCube(GtkDrawingArea* area, cairo_t* cr, int width, int, gpointer data) {
    auto& app = *static_cast<App*>(data);
    const double size = width;
    const bool dark = stl::IsDarkColor(app.background);
    const double inset = size * 0.06;
    cairo_arc(cr, size / 2, size / 2, size / 2 - inset, 0, 2 * Pi);
    cairo_set_source_rgba(cr, dark ? 1 : 0, dark ? 1 : 0, dark ? 1 : 0, dark ? 28 / 255.0 : 20 / 255.0);
    cairo_fill(cr);
    const CubeProjection projection(app.view, size);
    constexpr double Local = 50;
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    for (int i = 0; i < int(std::size(Faces)); ++i) {
        const auto& face = Faces[i];
        const double facing = projection.Facing(face);
        if (facing <= 0.001) continue;
        Vec2 corners[4];
        projection.Corners(face, corners);
        const int tint = int(facing * 40);
        cairo_move_to(cr, corners[0].x, corners[0].y);
        for (int k = 1; k < 4; ++k) cairo_line_to(cr, corners[k].x, corners[k].y);
        cairo_close_path(cr);
        if (i == app.hoverFace) SetSource(cr, Amber);
        else cairo_set_source_rgb(cr, (150 + tint) / 255.0, (158 + tint) / 255.0, (170 + tint) / 255.0);
        cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, 20 / 255.0, 24 / 255.0, 30 / 255.0, 150 / 255.0);
        cairo_set_line_width(cr, 1.2);
        cairo_stroke(cr);
        if (facing < 0.12) continue;
        // Map the label square onto the face so the text turns and foreshortens with it.
        double centre[3]{};
        centre[face.axis] = face.sign;
        const auto c = projection.Point(centre);
        const auto r = projection.Vector(face.right);
        const auto u = projection.Vector(face.up);
        cairo_save(cr);
        cairo_matrix_t matrix;
        cairo_matrix_init(&matrix, r.x / Local, r.y / Local, -u.x / Local, -u.y / Local, c.x, c.y);
        cairo_transform(cr, &matrix);
        PangoLayout* layout = Layout(GTK_WIDGET(area), cr, T(face.label), 46, PANGO_WEIGHT_BOLD);
        int w = 0, h = 0;
        pango_layout_get_pixel_size(layout, &w, &h);
        const double fit = std::min(1.0, 1.7 * Local / std::max(w, 1));
        cairo_scale(cr, fit, fit);
        cairo_move_to(cr, -w / 2.0, -h / 2.0);
        SetSource(cr, InkOnLight, std::clamp((facing - 0.12) / 0.25, 0.0, 1.0));
        pango_cairo_show_layout(cr, layout);
        g_object_unref(layout);
        cairo_restore(cr);
    }
}

void ShowCubeMenu(App& app, double x, double y) {
    if (!app.cubeMenu) {
        app.cubeMenu = gtk_popover_new();
        GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        for (size_t i = 0; i < std::size(Faces); ++i) {
            GtkWidget* item = gtk_button_new_with_label(T(Faces[i].label).c_str());
            gtk_widget_add_css_class(item, "flat");
            g_object_set_data(G_OBJECT(item), "face", GINT_TO_POINTER(int(i)));
            g_signal_connect(item, "clicked", G_CALLBACK(+[](GtkButton* button, gpointer data) {
                auto& app = *static_cast<App*>(data);
                gtk_popover_popdown(GTK_POPOVER(app.cubeMenu));
                PickFace(app, Faces[GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "face"))]);
            }), &app);
            gtk_box_append(GTK_BOX(box), item);
        }
        gtk_popover_set_child(GTK_POPOVER(app.cubeMenu), box);
        gtk_widget_set_parent(app.cubeMenu, app.cube);
    }
    const GdkRectangle at{int(x), int(y), 1, 1};
    gtk_popover_set_pointing_to(GTK_POPOVER(app.cubeMenu), &at);
    gtk_popover_popup(GTK_POPOVER(app.cubeMenu));
}

GtkWidget* BuildCube(App& app) {
    GtkWidget* cube = gtk_drawing_area_new();
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(cube), 104);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(cube), 104);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(cube), DrawCube, &app, nullptr);
    gtk_widget_set_halign(cube, GTK_ALIGN_END);
    gtk_widget_set_valign(cube, GTK_ALIGN_START);
    gtk_widget_set_margin_top(cube, 10);
    gtk_widget_set_margin_end(cube, 10);
    gtk_widget_set_tooltip_text(cube, T(IDS_VIEW_CUBE).c_str());
    gtk_widget_set_cursor_from_name(cube, "pointer");
    GtkEventController* motion = gtk_event_controller_motion_new();
    g_signal_connect(motion, "motion", G_CALLBACK(+[](GtkEventControllerMotion*, double x, double y, gpointer data) {
        auto& app = *static_cast<App*>(data);
        const int face = CubeFaceAt(app, x, y);
        if (face != app.hoverFace) {
            app.hoverFace = face;
            gtk_widget_queue_draw(app.cube);
        }
    }), &app);
    g_signal_connect(motion, "leave", G_CALLBACK(+[](GtkEventControllerMotion*, gpointer data) {
        auto& app = *static_cast<App*>(data);
        app.hoverFace = -1;
        gtk_widget_queue_draw(app.cube);
    }), &app);
    gtk_widget_add_controller(cube, motion);
    GtkGesture* click = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click), 0);
    g_signal_connect(click, "released", G_CALLBACK(+[](GtkGestureClick* gesture, int, double x, double y, gpointer data) {
        auto& app = *static_cast<App*>(data);
        if (gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(gesture)) == GDK_BUTTON_SECONDARY) {
            ShowCubeMenu(app, x, y);
            return;
        }
        const int face = CubeFaceAt(app, x, y);
        if (face >= 0) PickFace(app, Faces[face]);
    }), &app);
    gtk_widget_add_controller(cube, GTK_EVENT_CONTROLLER(click));
    return cube;
}

// ---- Parts panel ---------------------------------------------------------------------------------

bool CanLoadColors(const App& app) {
    return app.hasColor && !app.colorsLoaded && (!app.colorsRequested || app.colorError);
}

void SelectPart(App& app, int index) {
    if (index == app.selectedPart) return;
    app.selectedPart = index;
    StopAnimation(app);
    app.view = {app.view.yaw, app.view.pitch, 1, 0, 0};
    Refresh(app);
}

GtkWidget* Label(const std::string& text, const char* css = nullptr) {
    GtkWidget* label = gtk_label_new(text.c_str());
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
    if (css) gtk_widget_add_css_class(label, css);
    return label;
}

void DrawColorDot(GtkDrawingArea*, cairo_t* cr, int width, int height, gpointer data) {
    auto& app = *static_cast<App*>(data);
    const double r = std::min(width, height) / 2.0;
    if (app.colorsLoaded) {
        cairo_arc(cr, width / 2.0, height / 2.0, r, 0, 2 * Pi);
        cairo_set_source_rgb(cr, 100 / 255.0, 207 / 255.0, 148 / 255.0);
        cairo_fill(cr);
    } else {
        cairo_arc(cr, width / 2.0, height / 2.0, r - 0.75, 0, 2 * Pi);
        SetSource(cr, stl::IsDarkColor(app.background) ? Amber : DeepAmber);
        cairo_set_line_width(cr, 1.5);
        cairo_stroke(cr);
    }
}

GtkWidget* BuildPanel(App& app) {
    app.panel = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(app.panel, "stlqv-card");
    gtk_widget_set_halign(app.panel, GTK_ALIGN_START);
    gtk_widget_set_valign(app.panel, GTK_ALIGN_START);
    gtk_widget_set_margin_start(app.panel, 12);
    gtk_widget_set_margin_top(app.panel, 12);
    gtk_widget_set_size_request(app.panel, 240, -1);

    app.slicedBox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_add_css_class(app.slicedBox, "stlqv-section");
    gtk_box_append(GTK_BOX(app.slicedBox), Label(T(IDS_SLICED_TITLE), "stlqv-strong"));
    gtk_box_append(GTK_BOX(app.slicedBox), Label(T(IDS_SLICED_DETAIL), "stlqv-small"));
    gtk_box_append(GTK_BOX(app.panel), app.slicedBox);

    app.colorBox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_add_css_class(app.colorBox, "stlqv-section");
    GtkWidget* line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    app.colorDot = gtk_drawing_area_new();
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(app.colorDot), 8);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(app.colorDot), 8);
    gtk_widget_set_valign(app.colorDot, GTK_ALIGN_CENTER);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(app.colorDot), DrawColorDot, &app, nullptr);
    gtk_box_append(GTK_BOX(line), app.colorDot);
    gtk_box_append(GTK_BOX(line), Label(T(IDS_HAS_COLOR), "stlqv-strong"));
    gtk_box_append(GTK_BOX(app.colorBox), line);
    app.colorStatus = Label("", "stlqv-small");
    gtk_widget_set_margin_start(app.colorStatus, 16);
    gtk_box_append(GTK_BOX(app.colorBox), app.colorStatus);
    app.loadColor = gtk_button_new_with_label(T(IDS_LOAD_COLORS).c_str());
    gtk_widget_add_css_class(app.loadColor, "stlqv-chip");
    gtk_widget_set_halign(app.loadColor, GTK_ALIGN_START);
    gtk_widget_set_margin_start(app.loadColor, 16);
    g_signal_connect(app.loadColor, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
        auto& app = *static_cast<App*>(data);
        if (!app.loading && CanLoadColors(app)) OpenModel(app, app.path, app.extendedLoad, true);
    }), &app);
    gtk_box_append(GTK_BOX(app.colorBox), app.loadColor);
    gtk_box_append(GTK_BOX(app.panel), app.colorBox);

    app.partsDivider = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_add_css_class(app.partsDivider, "stlqv-divider");
    gtk_box_append(GTK_BOX(app.panel), app.partsDivider);
    app.partsHeader = Label("", "stlqv-small");
    gtk_widget_add_css_class(app.partsHeader, "stlqv-header");
    gtk_box_append(GTK_BOX(app.panel), app.partsHeader);
    app.partsList = gtk_list_box_new();
    gtk_widget_add_css_class(app.partsList, "stlqv-parts");
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(app.partsList), GTK_SELECTION_SINGLE);
    g_signal_connect(app.partsList, "row-selected", G_CALLBACK(+[](GtkListBox*, GtkListBoxRow* row, gpointer data) {
        auto& app = *static_cast<App*>(data);
        if (app.fillingParts || !row) return;
        SelectPart(app, gtk_list_box_row_get_index(row) - 1);
    }), &app);
    app.partsScroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(app.partsScroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(app.partsScroll), TRUE);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(app.partsScroll), 380);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(app.partsScroll), app.partsList);
    gtk_box_append(GTK_BOX(app.panel), app.partsScroll);
    return app.panel;
}

GtkWidget* PartRow(const std::string& name, size_t faces, bool strong) {
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget* label = Label(name, strong ? "stlqv-strong" : nullptr);
    gtk_widget_set_hexpand(label, TRUE);
    gtk_box_append(GTK_BOX(box), label);
    GtkWidget* count = gtk_label_new(T(IDS_FACES_SHORT, {Grouped(faces)}).c_str());
    gtk_widget_add_css_class(count, "stlqv-small");
    gtk_box_append(GTK_BOX(box), count);
    return box;
}

void LayoutParts(App& app) {
    if (!app.panel) return;
    const bool show = app.faces > 0 && (app.partList.size() > 1 || app.hasColor || app.sliced);
    gtk_widget_set_visible(app.panel, show);
    const bool dark = stl::IsDarkColor(app.background);
    gtk_widget_remove_css_class(app.panel, dark ? "on-light" : "on-dark");
    gtk_widget_add_css_class(app.panel, dark ? "on-dark" : "on-light");
    if (!show) return;
    gtk_widget_set_visible(app.slicedBox, app.sliced);
    gtk_widget_set_visible(app.colorBox, app.hasColor);
    gtk_label_set_text(GTK_LABEL(app.colorStatus),
                       T(app.colorsLoaded ? IDS_COLOR_LOADED
                         : app.colorError ? IDS_COLOR_FAILED
                         : app.colorsRequested ? IDS_COLOR_NONE
                         : IDS_COLOR_SHAPE_ONLY).c_str());
    gtk_widget_set_visible(app.loadColor, CanLoadColors(app));
    gtk_button_set_label(GTK_BUTTON(app.loadColor), T(app.loading ? IDS_LOADING_COLORS : IDS_LOAD_COLORS).c_str());
    gtk_widget_set_sensitive(app.loadColor, !app.loading);
    gtk_widget_queue_draw(app.colorDot);
    const bool list = app.partList.size() > 1;
    gtk_widget_set_visible(app.partsDivider, list && (app.hasColor || app.sliced));
    gtk_widget_set_visible(app.partsHeader, list);
    gtk_widget_set_visible(app.partsScroll, list);
    if (!list) return;
    gtk_label_set_text(GTK_LABEL(app.partsHeader), T(IDS_OBJECTS_HEADER, {std::to_wstring(app.partList.size())}).c_str());
    app.fillingParts = true;
    gtk_list_box_remove_all(GTK_LIST_BOX(app.partsList));
    gtk_list_box_append(GTK_LIST_BOX(app.partsList), PartRow(T(IDS_SHOW_ALL), app.faces, true));
    for (const auto& part : app.partList)
        gtk_list_box_append(GTK_LIST_BOX(app.partsList), PartRow(U8(part.name), part.count, false));
    gtk_list_box_select_row(GTK_LIST_BOX(app.partsList),
                            gtk_list_box_get_row_at_index(GTK_LIST_BOX(app.partsList), app.selectedPart + 1));
    app.fillingParts = false;
}

// ---- Status bar ----------------------------------------------------------------------------------

std::string Escape(const std::string& text) {
    gchar* escaped = g_markup_escape_text(text.c_str(), -1);
    std::string out(escaped);
    g_free(escaped);
    return out;
}

void UpdateStatus(App& app) {
    if (!app.status) return;
    while (GtkWidget* child = gtk_widget_get_first_child(app.status)) gtk_box_remove(GTK_BOX(app.status), child);
    std::vector<std::string> fields;   // Pango markup
    std::string right;
    const auto muted = [](const std::string& text) { return "<span alpha=\"70%\">" + Escape(text) + "</span>"; };
    if (app.faces > 0) {
        const bool single = app.selectedPart >= 0 && size_t(app.selectedPart) < app.partList.size();
        const auto* part = single ? &app.partList[size_t(app.selectedPart)] : nullptr;
        if (part) fields.push_back("<b>" + Escape(U8(part->name)) + "</b>");
        const double dims[3] = {part ? part->size[0] : app.mesh.width, part ? part->size[1] : app.mesh.depth,
                                part ? part->size[2] : app.mesh.height};
        const std::string suffix = U8(UnitSuffix(app));
        std::string size;
        for (int axis = 0; axis < 3; ++axis) {
            const auto* c = render::AxisColors[axis];
            char value[64];
            std::snprintf(value, sizeof(value), " %.5g%s", dims[axis], axis < 2 ? "    " : "");
            size += "<span foreground=\"" + Hex(RGB(int(c[0] * 255), int(c[1] * 255), int(c[2] * 255))) + "\"><b>" +
                    std::string(1, char(render::AxisNames[axis])) + "</b></span>" + Escape(value);
        }
        if (!suffix.empty()) size += muted(suffix);
        fields.push_back(size);
        fields.push_back(muted(T(IDS_FOOTER_FACES, {Grouped(part ? part->count : app.faces)})));
        if (const auto grid = GridFor(app); grid.step > 0)
            fields.push_back(muted(T(IDS_FOOTER_GRID, {FormatLength(grid.step, EffectiveUnit(app)) + UnitSuffix(app)})));
        std::string format = U8(app.format);
        if (app.hasColor) format += T(app.colorsLoaded ? IDS_FOOTER_COLORS_LOADED : IDS_FOOTER_COLORS_AVAILABLE);
        fields.push_back(muted(format));
        if (app.sliced) fields.push_back(muted(T(IDS_FOOTER_SLICED)));
        if (app.gpuModel) {
            right = "OpenGL";
            if (app.renderer.Software()) right += T(IDS_FOOTER_SOFTWARE);
        } else {
            right = T(IDS_FOOTER_CPU);
        }
    } else {
        const std::string all = T(IDS_FOOTER_HINT);
        size_t start = 0;
        while (start <= all.size()) {
            size_t end = all.find("·", start);
            if (end == std::string::npos) end = all.size();
            std::string piece = all.substr(start, end - start);
            piece.erase(0, piece.find_first_not_of(' '));
            piece.erase(piece.find_last_not_of(' ') + 1);
            if (!piece.empty()) fields.push_back(muted(piece));
            start = end + std::string("·").size();
        }
    }
    for (size_t i = 0; i < fields.size(); ++i) {
        if (i) {
            GtkWidget* divider = gtk_separator_new(GTK_ORIENTATION_VERTICAL);
            gtk_widget_add_css_class(divider, "stlqv-rule");
            gtk_box_append(GTK_BOX(app.status), divider);
        }
        GtkWidget* label = gtk_label_new(nullptr);
        gtk_label_set_markup(GTK_LABEL(label), fields[i].c_str());
        gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
        gtk_box_append(GTK_BOX(app.status), label);
    }
    GtkWidget* spacer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_hexpand(spacer, TRUE);
    gtk_box_append(GTK_BOX(app.status), spacer);
    if (!right.empty()) {
        GtkWidget* label = gtk_label_new(nullptr);
        gtk_label_set_markup(GTK_LABEL(label), muted(right).c_str());
        if (app.glReady) gtk_widget_set_tooltip_text(label, app.renderer.Name().c_str());
        gtk_box_append(GTK_BOX(app.status), label);
    }
}

// ---- Theme -------------------------------------------------------------------------------------

// Accent amber and graphite chrome, matching the Windows 2.0 look. Two variants: dark and light.
std::string Css(bool darkChrome) {
    std::string css = darkChrome ? R"(
:root {
  --window-bg-color: #1b2027; --window-fg-color: #eceff2;
  --headerbar-bg-color: #1b2027; --headerbar-backdrop-color: #1b2027; --headerbar-fg-color: #eceff2;
  --headerbar-shade-color: #2e3640;
  --view-bg-color: #14181e; --dialog-bg-color: #1b2027; --popover-bg-color: #222831;
  --sidebar-bg-color: #1b2027; --card-bg-color: rgba(255,255,255,0.04);
  --accent-color: #ffb547;
}
)" : R"(
:root {
  --window-bg-color: #f8f9fa; --window-fg-color: #1b2027;
  --headerbar-bg-color: #f8f9fa; --headerbar-backdrop-color: #f8f9fa; --headerbar-fg-color: #1b2027;
  --headerbar-shade-color: #d4d9df;
  --view-bg-color: #ffffff; --dialog-bg-color: #f8f9fa; --popover-bg-color: #ffffff;
  --accent-color: #a66000;
}
)";
    css += R"(
:root { --accent-bg-color: #ffb547; --accent-fg-color: #1b2027; }
.stlqv-status { padding: 0 20px; min-height: 36px; border-top: 1px solid var(--headerbar-shade-color); }
.stlqv-status > label { margin: 0 2px; }
.stlqv-status > separator.stlqv-rule { margin: 11px 12px; background: var(--headerbar-shade-color); min-width: 1px; }
.stlqv-card { border-radius: 8px; padding: 8px 0; }
.stlqv-card.on-dark { background: rgba(10,16,26,0.59); border: 1px solid rgba(255,255,255,0.16); color: #eceff2; }
.stlqv-card.on-light { background: rgba(255,255,255,0.67); border: 1px solid rgba(0,0,0,0.16); color: #1b2027; }
.stlqv-card .stlqv-section { padding: 4px 12px 8px 12px; }
.stlqv-card .stlqv-strong { font-weight: 700; font-size: 13px; }
.stlqv-card .stlqv-small { font-size: 11px; opacity: 0.72; }
.stlqv-card .stlqv-header { padding: 8px 12px 4px 12px; }
.stlqv-card separator.stlqv-divider { margin: 0 12px; }
.stlqv-card list.stlqv-parts { background: transparent; color: inherit; }
.stlqv-card list.stlqv-parts > row { padding: 6px 12px; margin: 0 6px; border-radius: 4px; }
.stlqv-card list.stlqv-parts > row:selected { background: rgba(255,181,71,0.24); box-shadow: inset 3px 0 #ffb547; }
.stlqv-card button.stlqv-chip { min-height: 26px; padding: 0 12px; border-radius: 13px; font-size: 12px; }
.stlqv-card.on-dark button.stlqv-chip { color: #ffb547; border: 1px solid #ffb547; background: rgba(24,29,36,0.8); }
.stlqv-card.on-light button.stlqv-chip { color: #a66000; border: 1px solid #a66000; background: rgba(241,243,246,0.9); }
)";
    return css;
}

void UpdateViewColors(App& app) {
    AdwStyleManager* manager = adw_style_manager_get_default();
    const bool chromeDark = adw_style_manager_get_dark(manager);
    const auto theme = stl::MakeTheme(stl::ThemeMode(app.themeMode), app.customBackground, chromeDark);
    app.background = theme.view;
    if (!app.css) {
        app.css = gtk_css_provider_new();
        gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(app.css),
                                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    }
    gtk_css_provider_load_from_string(app.css, Css(chromeDark).c_str());
    LayoutParts(app);
    Refresh(app);
}

// Only colours change, so applying a theme is a repaint; nothing is reloaded and the model colour
// is left alone. Automatic follows the desktop (or dark when it reports nothing).
void ApplyTheme(App& app) {
    AdwStyleManager* manager = adw_style_manager_get_default();
    AdwColorScheme scheme = ADW_COLOR_SCHEME_DEFAULT;
    switch (app.themeMode) {
    case stl::ThemeDark: scheme = ADW_COLOR_SCHEME_FORCE_DARK; break;
    case stl::ThemeLight: scheme = ADW_COLOR_SCHEME_FORCE_LIGHT; break;
    case stl::ThemeCustom:
        scheme = stl::IsDarkColor(app.customBackground) ? ADW_COLOR_SCHEME_FORCE_DARK : ADW_COLOR_SCHEME_FORCE_LIGHT;
        break;
    default:
        scheme = adw_style_manager_get_system_supports_color_schemes(manager) ? ADW_COLOR_SCHEME_DEFAULT
                                                                              : ADW_COLOR_SCHEME_FORCE_DARK;
    }
    adw_style_manager_set_color_scheme(manager, scheme);
    UpdateViewColors(app);
    UpdateSettings(app);
}

// ---- Settings dialog -----------------------------------------------------------------------------

GtkStringList* Strings(std::initializer_list<std::string> items) {
    GtkStringList* list = gtk_string_list_new(nullptr);
    for (const auto& item : items) gtk_string_list_append(list, item.c_str());
    return list;
}

void UpdateSettings(App& app) {
    if (!app.settingsDialog) return;
    app.updatingSettings = true;
    std::string note;
    if (!app.fileUnit.empty()) note = T(IDS_FILE_UNIT, {app.fileUnit.substr(1)});
    else if (app.faces > 0) note = T(IDS_FILE_NO_UNIT);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(app.unitRow), note.c_str());
    adw_combo_row_set_selected(ADW_COMBO_ROW(app.themeRow), guint(app.themeMode));
    const GdkRGBA background = ToRgba(app.customBackground), model = ToRgba(app.modelColor);
    gtk_color_dialog_button_set_rgba(GTK_COLOR_DIALOG_BUTTON(app.backgroundButton), &background);
    gtk_color_dialog_button_set_rgba(GTK_COLOR_DIALOG_BUTTON(app.modelButton), &model);
    const std::string renderer = app.glReady ? app.renderer.Name() + (app.renderer.Software() ? T(IDS_FOOTER_SOFTWARE) : "")
                                             : T(IDS_FOOTER_CPU);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(app.rendererRow), T(IDS_RENDERER_NOTE, {lang::Widen(renderer)}).c_str());
    app.updatingSettings = false;
}

void ReloadForModelColor(App& app) {
    // The model colour is baked into the vertices of files whose colours are loaded.
    if (app.colorsLoaded && !app.loading && !app.path.empty()) {
        app.keepView = true;
        OpenModel(app, app.path, app.extendedLoad);
    } else {
        RefreshView(app);
    }
}

GtkWidget* SwitchRow(App& app, unsigned title, bool active, void (*changed)(App&, bool)) {
    GtkWidget* row = adw_switch_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), T(title).c_str());
    adw_switch_row_set_active(ADW_SWITCH_ROW(row), active);
    g_object_set_data(G_OBJECT(row), "changed", reinterpret_cast<gpointer>(changed));
    g_signal_connect(row, "notify::active", G_CALLBACK(+[](GObject* row, GParamSpec*, gpointer data) {
        auto& app = *static_cast<App*>(data);
        if (app.updatingSettings) return;
        auto changed = reinterpret_cast<void (*)(App&, bool)>(g_object_get_data(row, "changed"));
        changed(app, adw_switch_row_get_active(ADW_SWITCH_ROW(row)));
    }), &app);
    return row;
}

void ShowSettings(App& app) {
    if (app.settingsDialog) return;
    AdwDialog* dialog = adw_preferences_dialog_new();
    adw_dialog_set_title(dialog, T(IDS_SETTINGS_TITLE).c_str());
    adw_dialog_set_content_width(dialog, 520);
    AdwPreferencesPage* page = ADW_PREFERENCES_PAGE(adw_preferences_page_new());

    // Display.
    GtkWidget* display = adw_preferences_group_new();
    adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(display), T(IDS_GROUP_DISPLAY).c_str());
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(display), SwitchRow(app, IDS_MENU_PERSPECTIVE, app.perspective,
        [](App& app, bool on) { app.perspective = on; settings::Write("Perspective", on); RefreshView(app); }));
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(display), SwitchRow(app, IDS_MENU_AXES, app.showAxes,
        [](App& app, bool on) { app.showAxes = on; settings::Write("ShowAxes", on); RefreshView(app); }));
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(display), SwitchRow(app, IDS_MENU_GRID, app.showGrid,
        [](App& app, bool on) { app.showGrid = on; settings::Write("ShowGrid", on); Refresh(app); }));
    app.unitRow = adw_combo_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(app.unitRow), T(IDS_MENU_UNITS).c_str());
    adw_combo_row_set_model(ADW_COMBO_ROW(app.unitRow),
                            G_LIST_MODEL(Strings({T(IDS_UNIT_MM), T(IDS_UNIT_CM), T(IDS_UNIT_M), T(IDS_UNIT_IN), T(IDS_UNIT_NONE)})));
    adw_combo_row_set_selected(ADW_COMBO_ROW(app.unitRow), guint(app.unit));
    g_signal_connect(app.unitRow, "notify::selected", G_CALLBACK(+[](GObject* row, GParamSpec*, gpointer data) {
        auto& app = *static_cast<App*>(data);
        if (app.updatingSettings) return;
        app.unit = int(std::min<guint>(adw_combo_row_get_selected(ADW_COMBO_ROW(row)), std::size(Units) - 1));
        settings::Write("Unit", app.unit);
        Refresh(app);
    }), &app);
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(display), app.unitRow);
    adw_preferences_page_add(page, ADW_PREFERENCES_GROUP(display));

    // Appearance: theme, custom background and model colour (which no theme changes).
    GtkWidget* appearance = adw_preferences_group_new();
    adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(appearance), T(IDS_GROUP_COLORS).c_str());
    app.themeRow = adw_combo_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(app.themeRow), T(IDS_THEME).c_str());
    adw_combo_row_set_model(ADW_COMBO_ROW(app.themeRow), G_LIST_MODEL(Strings({T(IDS_THEME_AUTO), T(IDS_THEME_DARK),
                                                                                 T(IDS_THEME_LIGHT), T(IDS_THEME_CUSTOM)})));
    adw_combo_row_set_selected(ADW_COMBO_ROW(app.themeRow), guint(app.themeMode));
    g_signal_connect(app.themeRow, "notify::selected", G_CALLBACK(+[](GObject* row, GParamSpec*, gpointer data) {
        auto& app = *static_cast<App*>(data);
        const int mode = int(adw_combo_row_get_selected(ADW_COMBO_ROW(row)));
        if (app.updatingSettings || mode > int(stl::ThemeCustom) || mode == app.themeMode) return;
        app.themeMode = mode;
        settings::Write("Theme", mode);
        ApplyTheme(app);
    }), &app);
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(appearance), app.themeRow);

    const auto colorRow = [&](unsigned title, GtkWidget*& button, void (*changed)(App&, COLORREF)) {
        GtkWidget* row = adw_action_row_new();
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), T(title).c_str());
        GtkColorDialog* picker = gtk_color_dialog_new();
        gtk_color_dialog_set_with_alpha(picker, FALSE);
        button = gtk_color_dialog_button_new(picker);
        gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
        g_object_set_data(G_OBJECT(button), "changed", reinterpret_cast<gpointer>(changed));
        g_signal_connect(button, "notify::rgba", G_CALLBACK(+[](GObject* button, GParamSpec*, gpointer data) {
            auto& app = *static_cast<App*>(data);
            if (app.updatingSettings) return;
            auto changed = reinterpret_cast<void (*)(App&, COLORREF)>(g_object_get_data(button, "changed"));
            changed(app, FromRgba(*gtk_color_dialog_button_get_rgba(GTK_COLOR_DIALOG_BUTTON(button))));
        }), &app);
        adw_action_row_add_suffix(ADW_ACTION_ROW(row), button);
        adw_action_row_set_activatable_widget(ADW_ACTION_ROW(row), button);
        adw_preferences_group_add(ADW_PREFERENCES_GROUP(appearance), row);
    };
    // Picking a background switches to the custom theme.
    colorRow(IDS_MENU_BACKGROUND, app.backgroundButton, [](App& app, COLORREF color) {
        app.customBackground = color;
        settings::Write("Background", int(color));
        app.themeMode = stl::ThemeCustom;
        settings::Write("Theme", app.themeMode);
        ApplyTheme(app);
    });
    colorRow(IDS_MENU_MODEL_COLOR, app.modelButton, [](App& app, COLORREF color) {
        if (color == app.modelColor) return;
        app.modelColor = color;
        settings::Write("Model", int(color));
        ReloadForModelColor(app);
    });
    GtkWidget* resetRow = adw_action_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(resetRow), T(IDS_MENU_RESET_COLORS).c_str());
    GtkWidget* resetButton = gtk_button_new_with_label(T(IDS_MENU_RESET_COLORS).c_str());
    gtk_widget_set_valign(resetButton, GTK_ALIGN_CENTER);
    g_signal_connect(resetButton, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
        auto& app = *static_cast<App*>(data);
        const bool modelChanged = app.modelColor != stl::Palette{}.model;
        app.modelColor = stl::Palette{}.model;
        app.customBackground = stl::Palette{}.background;
        settings::Write("Model", int(app.modelColor));
        settings::Write("Background", int(app.customBackground));
        ApplyTheme(app);
        if (modelChanged) ReloadForModelColor(app);
    }), &app);
    adw_action_row_add_suffix(ADW_ACTION_ROW(resetRow), resetButton);
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(appearance), resetRow);
    adw_preferences_page_add(page, ADW_PREFERENCES_GROUP(appearance));

    // Automatic colour loading, per format.
    GtkWidget* colors = adw_preferences_group_new();
    adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(colors), T(IDS_MENU_AUTO_COLORS).c_str());
    for (size_t i = 0; i < std::size(ColorFormats); ++i) {
        GtkWidget* row = adw_switch_row_new();
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), ColorFormats[i]);
        adw_switch_row_set_active(ADW_SWITCH_ROW(row), app.autoColors[i]);
        g_object_set_data(G_OBJECT(row), "format", GINT_TO_POINTER(int(i)));
        g_signal_connect(row, "notify::active", G_CALLBACK(+[](GObject* row, GParamSpec*, gpointer data) {
            auto& app = *static_cast<App*>(data);
            const size_t format = size_t(GPOINTER_TO_INT(g_object_get_data(row, "format")));
            app.autoColors[format] = adw_switch_row_get_active(ADW_SWITCH_ROW(row));
            settings::Write(AutoColorSettings[format], app.autoColors[format]);
        }), &app);
        adw_preferences_group_add(ADW_PREFERENCES_GROUP(colors), row);
    }
    adw_preferences_page_add(page, ADW_PREFERENCES_GROUP(colors));

    // General: language (applies after a restart) and the renderer in use.
    GtkWidget* general = adw_preferences_group_new();
    adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(general), T(IDS_GROUP_GENERAL).c_str());
    adw_preferences_group_set_description(ADW_PREFERENCES_GROUP(general),
        T(IDS_MENU_VERSION, {lang::Widen(std::string(STLQV_VERSION_LABEL) + " · " + T(IDS_ABOUT_LINE))}).c_str());
    app.languageRow = adw_combo_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(app.languageRow), T(IDS_MENU_LANGUAGE).c_str());
    adw_combo_row_set_model(ADW_COMBO_ROW(app.languageRow), G_LIST_MODEL(Strings({T(IDS_LANGUAGE_AUTO), "English", "繁體中文"})));
    adw_combo_row_set_selected(ADW_COMBO_ROW(app.languageRow),
                               guint(std::clamp(settings::Read("Language", lang::Automatic), 0, 2)));
    g_signal_connect(app.languageRow, "notify::selected", G_CALLBACK(+[](GObject* row, GParamSpec*, gpointer data) {
        auto& app = *static_cast<App*>(data);
        if (app.updatingSettings) return;
        settings::Write("Language", int(adw_combo_row_get_selected(ADW_COMBO_ROW(row))));
        adw_action_row_set_subtitle(ADW_ACTION_ROW(row), T(IDS_LANGUAGE_RESTART).c_str());
    }), &app);
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(general), app.languageRow);
    app.rendererRow = adw_action_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(app.rendererRow), T(IDS_MENU_RENDERER).c_str());
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(general), app.rendererRow);
    adw_preferences_page_add(page, ADW_PREFERENCES_GROUP(general));

    adw_preferences_dialog_add(ADW_PREFERENCES_DIALOG(dialog), page);
    app.settingsDialog = GTK_WIDGET(dialog);
    g_signal_connect(dialog, "closed", G_CALLBACK(+[](AdwDialog*, gpointer data) {
        auto& app = *static_cast<App*>(data);
        app.settingsDialog = app.unitRow = app.themeRow = app.backgroundButton = app.modelButton = app.languageRow =
            app.rendererRow = nullptr;
    }), &app);
    UpdateSettings(app);
    adw_dialog_present(dialog, app.window);
}

// ---- Window --------------------------------------------------------------------------------------

void Browse(App& app) {
    GtkFileDialog* dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dialog, T(IDS_OPEN_TITLE).c_str());
    GListStore* filters = g_list_store_new(GTK_TYPE_FILE_FILTER);
    GtkFileFilter* models = gtk_file_filter_new();
    gtk_file_filter_set_name(models, (T(IDS_FILTER_MODELS) + " (*.stl, *.3mf, *.obj, *.ply)").c_str());
    for (const char* suffix : {"stl", "3mf", "obj", "ply"}) gtk_file_filter_add_suffix(models, suffix);
    g_list_store_append(filters, models);
    for (const char* suffix : {"stl", "3mf", "obj", "ply"}) {
        GtkFileFilter* one = gtk_file_filter_new();
        std::string name = suffix;
        for (auto& c : name) c = char(std::toupper(static_cast<unsigned char>(c)));
        gtk_file_filter_set_name(one, (name + " (*." + suffix + ")").c_str());
        gtk_file_filter_add_suffix(one, suffix);
        g_list_store_append(filters, one);
        g_object_unref(one);
    }
    GtkFileFilter* all = gtk_file_filter_new();
    gtk_file_filter_set_name(all, T(IDS_FILTER_ALL).c_str());
    gtk_file_filter_add_pattern(all, "*");
    g_list_store_append(filters, all);
    g_object_unref(all);
    gtk_file_dialog_set_filters(dialog, G_LIST_MODEL(filters));
    gtk_file_dialog_set_default_filter(dialog, models);
    g_object_unref(models);
    g_object_unref(filters);
    gtk_file_dialog_open(dialog, GTK_WINDOW(app.window), nullptr, [](GObject* source, GAsyncResult* result, gpointer data) {
        auto& app = *static_cast<App*>(data);
        GFile* file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), result, nullptr);
        if (!file) return;
        if (char* path = g_file_get_path(file)) {
            app.keepView = false;
            OpenModel(app, path);
            g_free(path);
        }
        g_object_unref(file);
    }, &app);
    g_object_unref(dialog);
}

GtkWidget* TextButton(unsigned id, const char* css = nullptr) {
    GtkWidget* button = gtk_button_new_with_label(T(id).c_str());
    if (css) gtk_widget_add_css_class(button, css);
    return button;
}

App* BuildWindow(GtkApplication* application) {
    auto* app = new App();
    app->application = application;
    app->autoColors = {};
    for (size_t i = 0; i < app->autoColors.size(); ++i) app->autoColors[i] = settings::Read(AutoColorSettings[i], 0) != 0;
    app->showAxes = settings::Read("ShowAxes", 1) != 0;
    app->showGrid = settings::Read("ShowGrid", 1) != 0;
    app->perspective = settings::Read("Perspective", 1) != 0;
    app->unit = std::clamp(settings::Read("Unit", 0), 0, int(std::size(Units)) - 1);
    app->themeMode = std::clamp(settings::Read("Theme", stl::ThemeAuto), 0, int(stl::ThemeCustom));
    app->customBackground = COLORREF(settings::Read("Background", int(stl::Palette{}.background))) & 0xffffff;
    app->modelColor = COLORREF(settings::Read("Model", int(stl::Palette{}.model))) & 0xffffff;

    app->window = adw_application_window_new(application);
    gtk_window_set_default_size(GTK_WINDOW(app->window), 1100, 720);
    gtk_window_set_icon_name(GTK_WINDOW(app->window), AppId);

    GtkWidget* header = adw_header_bar_new();
    app->title = adw_window_title_new("STL Quick View", "");
    adw_header_bar_set_title_widget(ADW_HEADER_BAR(header), app->title);
    app->open = TextButton(IDS_OPEN_MODEL, "suggested-action");
    app->reset = TextButton(IDS_RESET_VIEW);
    app->settingsButton = TextButton(IDS_SETTINGS);
    gtk_widget_set_sensitive(app->reset, FALSE);
    adw_header_bar_pack_end(ADW_HEADER_BAR(header), app->settingsButton);
    adw_header_bar_pack_end(ADW_HEADER_BAR(header), app->reset);
    adw_header_bar_pack_end(ADW_HEADER_BAR(header), app->open);
    g_signal_connect(app->open, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) { Browse(*static_cast<App*>(data)); }), app);
    g_signal_connect(app->reset, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) { ResetView(*static_cast<App*>(data)); }), app);
    g_signal_connect(app->settingsButton, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) { ShowSettings(*static_cast<App*>(data)); }), app);

    app->gl = gtk_gl_area_new();
    gtk_gl_area_set_required_version(GTK_GL_AREA(app->gl), 3, 3);
    gtk_gl_area_set_allowed_apis(GTK_GL_AREA(app->gl), GDK_GL_API_GL);
    gtk_gl_area_set_has_depth_buffer(GTK_GL_AREA(app->gl), TRUE);
    gtk_gl_area_set_auto_render(GTK_GL_AREA(app->gl), TRUE);
    gtk_widget_set_hexpand(app->gl, TRUE);
    gtk_widget_set_vexpand(app->gl, TRUE);
    g_signal_connect(app->gl, "realize", G_CALLBACK(OnGlRealize), app);
    g_signal_connect(app->gl, "unrealize", G_CALLBACK(OnGlUnrealize), app);
    g_signal_connect(app->gl, "render", G_CALLBACK(OnGlRender), app);
    AttachInput(*app, app->gl);

    app->hud = gtk_drawing_area_new();
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(app->hud), DrawHud, app, nullptr);
    gtk_widget_set_can_target(app->hud, FALSE);

    app->overlay = gtk_overlay_new();
    gtk_overlay_set_child(GTK_OVERLAY(app->overlay), app->gl);
    gtk_overlay_add_overlay(GTK_OVERLAY(app->overlay), app->hud);
    gtk_overlay_add_overlay(GTK_OVERLAY(app->overlay), BuildPanel(*app));
    app->cube = BuildCube(*app);
    gtk_overlay_add_overlay(GTK_OVERLAY(app->overlay), app->cube);

    app->status = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(app->status, "stlqv-status");

    GtkWidget* toolbar = adw_toolbar_view_new();
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(toolbar), header);
    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(toolbar), app->overlay);
    adw_toolbar_view_add_bottom_bar(ADW_TOOLBAR_VIEW(toolbar), app->status);
    adw_application_window_set_content(ADW_APPLICATION_WINDOW(app->window), toolbar);

    // Drop a file anywhere on the window.
    GtkDropTarget* drop = gtk_drop_target_new(GDK_TYPE_FILE_LIST, GDK_ACTION_COPY);
    g_signal_connect(drop, "drop", G_CALLBACK(+[](GtkDropTarget*, const GValue* value, double, double, gpointer data) -> gboolean {
        auto& app = *static_cast<App*>(data);
        auto* list = static_cast<GdkFileList*>(g_value_get_boxed(value));
        GSList* files = list ? gdk_file_list_get_files(list) : nullptr;
        bool opened = false;
        if (files) {
            if (char* path = g_file_get_path(G_FILE(files->data))) {
                app.keepView = false;
                OpenModel(app, path);
                g_free(path);
                opened = true;
            }
        }
        g_slist_free(files);
        return opened;
    }), app);
    gtk_widget_add_controller(app->window, GTK_EVENT_CONTROLLER(drop));

    // Keys: Ctrl+O, Home, A, G, P (ignored while a dialog is open).
    GtkEventController* keys = gtk_event_controller_key_new();
    g_signal_connect(keys, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey*, guint key, guint, GdkModifierType state, gpointer data) -> gboolean {
        auto& app = *static_cast<App*>(data);
        if (adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(app.window))) return FALSE;
        const bool control = state & GDK_CONTROL_MASK;
        if (control && (key == GDK_KEY_o || key == GDK_KEY_O)) { Browse(app); return TRUE; }
        if (state & (GDK_CONTROL_MASK | GDK_ALT_MASK | GDK_SUPER_MASK)) return FALSE;
        switch (key) {
        case GDK_KEY_Home: ResetView(app); return TRUE;
        case GDK_KEY_a: case GDK_KEY_A: Toggle(app, app.showAxes, "ShowAxes"); return TRUE;
        case GDK_KEY_g: case GDK_KEY_G: Toggle(app, app.showGrid, "ShowGrid"); return TRUE;
        case GDK_KEY_p: case GDK_KEY_P: Toggle(app, app.perspective, "Perspective"); return TRUE;
        default: return FALSE;
        }
    }), app);
    gtk_widget_add_controller(app->window, keys);

    g_signal_connect(app->window, "close-request", G_CALLBACK(+[](GtkWindow*, gpointer data) -> gboolean {
        static_cast<App*>(data)->closing = true;
        return FALSE;
    }), app);

    g_signal_connect(adw_style_manager_get_default(), "notify::dark", G_CALLBACK(+[](GObject*, GParamSpec*, gpointer data) {
        auto& app = *static_cast<App*>(data);
        if (!app.closing) UpdateViewColors(app);
    }), app);

    SetTitle(*app);
    ApplyTheme(*app);
    LayoutParts(*app);
    UpdateStatus(*app);
    gtk_window_present(GTK_WINDOW(app->window));
    // Testing aid: STLQV_SNAPSHOT=file.png saves the window after a moment and quits.
    if (g_getenv("STLQV_SNAPSHOT")) {
        g_timeout_add(2500, [](gpointer data) -> gboolean {
            auto& app = *static_cast<App*>(data);
            GdkPaintable* paintable = gtk_widget_paintable_new(app.window);
            GtkSnapshot* snapshot = gtk_snapshot_new();
            gdk_paintable_snapshot(paintable, snapshot, gtk_widget_get_width(app.window), gtk_widget_get_height(app.window));
            if (GskRenderNode* node = gtk_snapshot_free_to_node(snapshot)) {
                GskRenderer* renderer = gtk_native_get_renderer(GTK_NATIVE(app.window));
                GdkTexture* texture = gsk_renderer_render_texture(renderer, node, nullptr);
                gdk_texture_save_to_png(texture, g_getenv("STLQV_SNAPSHOT"));
                g_object_unref(texture);
                gsk_render_node_unref(node);
            }
            g_object_unref(paintable);
            gtk_window_close(GTK_WINDOW(app.window));
            return G_SOURCE_REMOVE;
        }, app);
    }
    return app;
}
}

int main(int argc, char** argv) {
    lang::Use(lang::Choice(std::clamp(settings::Read("Language", lang::Automatic), 0, 2)));
    g_set_application_name("STL Quick View");
    AdwApplication* application =
        adw_application_new(AppId, GApplicationFlags(G_APPLICATION_HANDLES_OPEN | G_APPLICATION_NON_UNIQUE));
    g_signal_connect(application, "activate", G_CALLBACK(+[](GApplication* application, gpointer) {
        BuildWindow(GTK_APPLICATION(application));
    }), nullptr);
    g_signal_connect(application, "open", G_CALLBACK(+[](GApplication* application, GFile** files, int count, const char*, gpointer) {
        App* app = BuildWindow(GTK_APPLICATION(application));
        if (count > 0) {
            if (char* path = g_file_get_path(files[0])) {
                OpenModel(*app, path);
                g_free(path);
            }
        }
    }), nullptr);
    const int status = g_application_run(G_APPLICATION(application), argc, argv);
    g_object_unref(application);
    return status;
}
