// Thumbnailer for GNOME Files (Nautilus) and other file managers that use the freedesktop
// thumbnailer spec. Usage: stlquickview-thumbnailer -s SIZE INPUT OUTPUT.png
//
// A 3MF shows the picture the slicer stored (first plate or package thumbnail). Everything else,
// and 3MF files without a picture, are drawn: a transparent silver-grey model, as on Windows.

#include "../core/formats.h"
#include "../core/strings.h"

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <glib.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <span>
#include <string>
#include <vector>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>

namespace {
constexpr uint64_t MaxFileBytes = 64ull * 1024 * 1024;
constexpr uint64_t ThumbnailUnpacked = 256ull * 1024 * 1024;
constexpr int MaxRenderSide = 512, MaxPictureSide = 1024, Supersample = 2;
// Pixels one picture may visit before Render stops: well above what layered models with large flat
// faces need, because stopping early leaves the picture unfinished.
constexpr uint64_t PixelBudget = 96'000'000;
constexpr stl::View Overview{0.65, 0.62};

class FileSource : public model::ByteSource {
public:
    explicit FileSource(const char* path) : fd(open(path, O_RDONLY | O_CLOEXEC)) {
        struct stat info {};
        if (fd >= 0 && fstat(fd, &info) == 0) size = uint64_t(info.st_size);
    }
    ~FileSource() override {
        if (fd >= 0) close(fd);
    }
    bool Ok() const { return fd >= 0; }
    uint64_t Size() const override { return size; }
    bool ReadAt(uint64_t offset, void* buffer, size_t count) const override {
        auto* out = static_cast<char*>(buffer);
        while (count) {
            const ssize_t got = pread(fd, out, count, off_t(offset));
            if (got <= 0) return false;
            out += got;
            offset += uint64_t(got);
            count -= size_t(got);
        }
        return true;
    }

private:
    int fd = -1;
    uint64_t size{};
};

bool Save(GdkPixbuf* pixbuf, const char* output) {
    GError* error = nullptr;
    const bool ok = gdk_pixbuf_save(pixbuf, output, "png", &error, nullptr);
    if (error) {
        std::fprintf(stderr, "%s\n", error->message);
        g_error_free(error);
    }
    return ok;
}

// The slicer's picture, trimmed of transparent margins and never enlarged.
bool SavePicture(const std::string& bytes, int size, const char* output) {
    GdkPixbufLoader* loader = gdk_pixbuf_loader_new();
    const bool written = gdk_pixbuf_loader_write(loader, reinterpret_cast<const guchar*>(bytes.data()), bytes.size(), nullptr);
    const bool closed = gdk_pixbuf_loader_close(loader, nullptr);
    GdkPixbuf* picture = written && closed ? gdk_pixbuf_loader_get_pixbuf(loader) : nullptr;
    if (!picture) {
        g_object_unref(loader);
        return false;
    }
    g_object_ref(picture);
    g_object_unref(loader);
    int left = 0, top = 0, right = gdk_pixbuf_get_width(picture), bottom = gdk_pixbuf_get_height(picture);
    if (gdk_pixbuf_get_has_alpha(picture) && gdk_pixbuf_get_n_channels(picture) == 4) {
        const guchar* pixels = gdk_pixbuf_read_pixels(picture);
        const int stride = gdk_pixbuf_get_rowstride(picture);
        int minX = right, minY = bottom, maxX = -1, maxY = -1;
        for (int y = 0; y < bottom; ++y)
            for (int x = 0; x < right; ++x)
                if (pixels[size_t(y) * size_t(stride) + size_t(x) * 4 + 3] > 8) {
                    minX = std::min(minX, x);
                    maxX = std::max(maxX, x);
                    minY = std::min(minY, y);
                    maxY = std::max(maxY, y);
                }
        if (maxX >= 0) {
            const int border = std::max(1, std::max(maxX - minX, maxY - minY) / 40);
            left = std::max(0, minX - border);
            top = std::max(0, minY - border);
            right = std::min(right, maxX + 1 + border);
            bottom = std::min(bottom, maxY + 1 + border);
        }
    }
    GdkPixbuf* cropped = gdk_pixbuf_new_subpixbuf(picture, left, top, right - left, bottom - top);
    const int width = right - left, height = bottom - top;
    const int limit = std::min(size, MaxPictureSide);
    const double scale = std::min(1.0, double(limit) / std::max(width, height));
    GdkPixbuf* scaled = gdk_pixbuf_scale_simple(cropped, std::max(1, int(width * scale)), std::max(1, int(height * scale)),
                                                GDK_INTERP_HYPER);
    const bool ok = scaled && Save(scaled, output);
    if (scaled) g_object_unref(scaled);
    g_object_unref(cropped);
    g_object_unref(picture);
    return ok;
}

bool SaveRender(const stl::Mesh& mesh, int size, const char* output) {
    const int side = std::clamp(size, 16, MaxRenderSide);
    const auto view = stl::FitView(mesh, Overview, 0.94);
    const auto frame = stl::Downsample(stl::Render(mesh, side * Supersample, side * Supersample, view, stl::MaxFaces,
                                                   PixelBudget, stl::Palette{}, true),
                                       Supersample);
    // Premultiplied 0xAARRGGBB to straight RGBA.
    GdkPixbuf* pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, frame.width, frame.height);
    guchar* pixels = gdk_pixbuf_get_pixels(pixbuf);
    const int stride = gdk_pixbuf_get_rowstride(pixbuf);
    for (int y = 0; y < frame.height; ++y) {
        for (int x = 0; x < frame.width; ++x) {
            const uint32_t p = frame.pixels[size_t(y) * size_t(frame.width) + size_t(x)];
            const unsigned a = p >> 24;
            guchar* out = pixels + size_t(y) * size_t(stride) + size_t(x) * 4;
            const auto straight = [a](unsigned c) { return guchar(a ? std::min(255u, (c * 255 + a / 2) / a) : 0); };
            out[0] = straight((p >> 16) & 255);
            out[1] = straight((p >> 8) & 255);
            out[2] = straight(p & 255);
            out[3] = guchar(a);
        }
    }
    const bool ok = Save(pixbuf, output);
    g_object_unref(pixbuf);
    return ok;
}
}

int main(int argc, char** argv) {
    int size = 256;
    std::vector<const char*> files;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "-s") == 0 && i + 1 < argc) size = std::atoi(argv[++i]);
        else files.push_back(argv[i]);
    }
    if (files.size() != 2 || size <= 0) {
        std::fprintf(stderr, "usage: stlquickview-thumbnailer -s SIZE INPUT OUTPUT\n");
        return 2;
    }
    lang::Use(lang::Automatic);
    const char* input = files[0];
    const char* output = files[1];
    std::string extension = std::filesystem::path(input).extension().string();
    for (auto& c : extension) c = char(std::tolower(static_cast<unsigned char>(c)));
    try {
        if (extension == ".3mf") {
            const FileSource source(input);
            if (!source.Ok()) return 1;
            const auto picture = model::ReadFirstPlateImage(source, unsigned(size));
            if (!picture.empty() && SavePicture(picture, size, output)) return 0;
        }
        GError* error = nullptr;
        GMappedFile* file = g_mapped_file_new(input, FALSE, &error);
        if (!file) {
            if (error) g_error_free(error);
            return 1;
        }
        const size_t length = g_mapped_file_get_length(file);
        if (length > MaxFileBytes && extension != ".3mf") {
            g_mapped_file_unref(file);
            return 1;
        }
        bool ok = false;
        try {
            const std::span<const char> bytes(g_mapped_file_get_contents(file), length);
            const auto model = model::Load(input, bytes, ThumbnailUnpacked, stl::Limits{std::max<uint64_t>(length, MaxFileBytes), stl::MaxFaces});
            ok = !model.mesh.triangles.empty() && SaveRender(model.mesh, size, output);
        } catch (...) {
            g_mapped_file_unref(file);
            throw;
        }
        g_mapped_file_unref(file);
        return ok ? 0 : 1;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
