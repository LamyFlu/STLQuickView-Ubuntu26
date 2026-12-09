#include "strings.h"
#include <algorithm>
#include <clocale>
#include <cstdlib>
#include <cstring>

// The text of both languages is compiled in (generated from lang/*.strings). The language is
// chosen once per process: the "Language" setting, or automatically from the locale (Chinese
// locales get Traditional Chinese, everything else English). STLQV_LANGUAGE=en or zh overrides.
namespace lang {
struct Entry { unsigned id; const char* text; };
extern const Entry EnglishTable[], ChineseTable[];
extern const size_t EnglishTableCount, ChineseTableCount;

namespace {
bool chinese = false;

bool LocaleIsChinese() {
    for (const char* name : {"LC_ALL", "LC_MESSAGES", "LANG"}) {
        const char* value = std::getenv(name);
        if (value && *value) return std::strncmp(value, "zh", 2) == 0;
    }
    return false;
}

const char* Find(const Entry* table, size_t count, unsigned id) {
    const Entry* end = table + count;
    const Entry* found = std::lower_bound(table, end, id, [](const Entry& e, unsigned key) { return e.id < key; });
    return found != end && found->id == id ? found->text : nullptr;
}
}

void Use(Choice choice) {
    if (const char* forced = std::getenv("STLQV_LANGUAGE"); forced && *forced) {
        chinese = std::strncmp(forced, "zh", 2) == 0;
        return;
    }
    chinese = choice == TraditionalChinese || (choice == Automatic && LocaleIsChinese());
}

bool Chinese() { return chinese; }

std::wstring Widen(std::string_view utf8) {
    std::wstring out;
    out.reserve(utf8.size());
    for (size_t i = 0; i < utf8.size();) {
        const auto byte = static_cast<unsigned char>(utf8[i]);
        int length = byte < 0x80 ? 1 : (byte >> 5) == 6 ? 2 : (byte >> 4) == 14 ? 3 : (byte >> 3) == 30 ? 4 : 0;
        char32_t code = length == 1 ? byte : length == 2 ? byte & 0x1f : length == 3 ? byte & 0x0f : byte & 0x07;
        bool valid = length > 0 && i + size_t(length) <= utf8.size();
        for (int k = 1; valid && k < length; ++k) {
            const auto next = static_cast<unsigned char>(utf8[i + size_t(k)]);
            if ((next >> 6) != 2) valid = false;
            code = (code << 6) | (next & 0x3f);
        }
        if (!valid || code > 0x10ffff || (code >= 0xd800 && code <= 0xdfff)) {
            out += L'\xfffd';
            ++i;
            continue;
        }
        out += wchar_t(code);
        i += size_t(length);
    }
    return out;
}

std::string Narrow(std::wstring_view wide) {
    std::string out;
    out.reserve(wide.size());
    for (const wchar_t c : wide) {
        auto code = char32_t(c);
        if (code > 0x10ffff || (code >= 0xd800 && code <= 0xdfff)) code = 0xfffd;
        if (code < 0x80) {
            out += char(code);
        } else if (code < 0x800) {
            out += char(0xc0 | (code >> 6));
            out += char(0x80 | (code & 0x3f));
        } else if (code < 0x10000) {
            out += char(0xe0 | (code >> 12));
            out += char(0x80 | ((code >> 6) & 0x3f));
            out += char(0x80 | (code & 0x3f));
        } else {
            out += char(0xf0 | (code >> 18));
            out += char(0x80 | ((code >> 12) & 0x3f));
            out += char(0x80 | ((code >> 6) & 0x3f));
            out += char(0x80 | (code & 0x3f));
        }
    }
    return out;
}

std::wstring Text(unsigned id, std::initializer_list<std::wstring_view> args) {
    const char* utf8 = chinese ? Find(ChineseTable, ChineseTableCount, id) : nullptr;
    if (!utf8) utf8 = Find(EnglishTable, EnglishTableCount, id);
    const std::wstring text = Widen(utf8 ? utf8 : "");
    std::wstring out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == L'{' && i + 2 < text.size() && text[i + 2] == L'}' && text[i + 1] >= L'0' &&
            size_t(text[i + 1] - L'0') < args.size()) {
            out += args.begin()[text[i + 1] - L'0'];
            i += 2;
        } else {
            out += text[i];
        }
    }
    return out;
}

std::string Utf8(unsigned id, std::initializer_list<std::wstring_view> args) { return Narrow(Text(id, args)); }
}
