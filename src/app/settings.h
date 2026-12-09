#pragma once
// User settings, kept in $XDG_CONFIG_HOME/stlquickview/settings.ini (usually ~/.config).
// Every value is an integer; colours are 0x00BBGGRR like the Windows version.

namespace settings {
int Read(const char* key, int fallback);
// Returns false when the file could not be written.
bool Write(const char* key, int value);
}
