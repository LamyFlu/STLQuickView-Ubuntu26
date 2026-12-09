#include "settings.h"
#include <glib.h>
#include <string>

namespace settings {
namespace {
constexpr char Group[] = "Settings";

std::string Folder() {
    gchar* path = g_build_filename(g_get_user_config_dir(), "stlquickview", nullptr);
    std::string folder(path);
    g_free(path);
    return folder;
}

std::string File() { return Folder() + "/settings.ini"; }

// Loaded on each call: the file is tiny, and the viewer and the thumbnailer stay in step.
GKeyFile* Load() {
    GKeyFile* file = g_key_file_new();
    g_key_file_load_from_file(file, File().c_str(), G_KEY_FILE_KEEP_COMMENTS, nullptr);
    return file;
}
}

int Read(const char* key, int fallback) {
    GKeyFile* file = Load();
    GError* error = nullptr;
    const int value = g_key_file_get_integer(file, Group, key, &error);
    g_key_file_unref(file);
    if (error) {
        g_error_free(error);
        return fallback;
    }
    return value;
}

bool Write(const char* key, int value) {
    GKeyFile* file = Load();
    g_key_file_set_integer(file, Group, key, value);
    g_mkdir_with_parents(Folder().c_str(), 0700);
    const gboolean saved = g_key_file_save_to_file(file, File().c_str(), nullptr);
    g_key_file_unref(file);
    return saved;
}
}
