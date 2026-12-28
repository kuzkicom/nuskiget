// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "pathsafe.h"

#include <nuski/core/unicode_norm.h>
#include <nuski/core/url.h>
#include <unordered_set>
#ifdef _WIN32
#include <windows.h>
#endif

namespace fractureget {
namespace fs = std::filesystem;
namespace {
std::string_view trim(std::string_view s) {
    auto start = s.find_first_not_of(" \t");
    return start == s.npos ? std::string_view{}
                           : s.substr(start, s.find_last_not_of(" \t") - start + 1);
}

std::optional<std::string> extended(std::string_view s) {
    auto first = s.find('\'');
    if (first == s.npos) return {};
    auto second = s.find('\'', first + 1);
    if (second == s.npos) return {};
    auto charset = nuski::core::caseFold(s.substr(0, first));
    auto bytes = nuski::core::Url::percentDecode(s.substr(second + 1));
    if (!bytes) return {};
    if (charset == "utf-8" && nuski::core::isValidUtf8(*bytes)) return bytes;
    if (charset != "iso-8859-1") return {};
    std::string result;
    for (unsigned char c : *bytes) {
        if (c < 128)
            result += static_cast<char>(c);
        else {
            result += static_cast<char>(0xc0 | (c >> 6));
            result += static_cast<char>(0x80 | (c & 63));
        }
    }
    return result;
}

void trimTail(std::string& name) {
    while (!name.empty() && (name.back() == ' ' || name.back() == '.'))
        name.pop_back();
}

bool reserved(std::string_view s) {
    auto base = nuski::core::caseFold(nuski::core::normalizeNfkc(trim(s.substr(0, s.find('.')))));
    if (base == "con" || base == "prn" || base == "aux" || base == "nul" || base == "conin$" ||
        base == "conout$")
        return true;
    return base.size() == 4 && (base.starts_with("com") || base.starts_with("lpt")) &&
           base[3] >= '1' && base[3] <= '9';
}

bool unsafe(char32_t cp) {
    if (cp < 32 || (cp >= 127 && cp <= 159)) return true;
    if (cp < 128)
        return std::string_view("/\\:<>\"|?*").find(static_cast<char>(cp)) !=
               std::string_view::npos;
    return cp == 0x061c || cp == 0x200e || cp == 0x200f || (cp >= 0x202a && cp <= 0x202e) ||
           (cp >= 0x2066 && cp <= 0x206f) || cp == 0xfeff || cp == 0x2028 || cp == 0x2029;
}

// For valid UTF-8 each UTF-16 code unit consumes at least one UTF-8 byte.
std::string fit(std::string_view name, std::string_view suffix) {
    auto dot = name.rfind('.');
    auto ext = dot != 0 && dot != name.npos ? name.substr(dot) : std::string_view{};
    if (ext.size() + suffix.size() > 250) ext = {};
    auto stem = nuski::core::truncateUtf8Bytes(name.substr(0, name.size() - ext.size()),
                                               255 - ext.size() - suffix.size());
    trimTail(stem);
    if (stem.empty()) stem = "file";
    return stem + std::string(suffix) + std::string(ext);
}

void fitFilename(std::string& name) {
    // Clipping can bring a 251-byte extension within the limit, exposing
    // spaces or dots at the end of the newly recognized stem.
    if (name.size() > 255) name = fit(name, {});
    name = fit(name, {});
}

std::string folded(std::string_view name) {
    return nuski::core::caseFold(nuski::core::normalizeNfc(name));
}
} // namespace

std::string sanitizeFilename(std::string_view name) {
    if (!nuski::core::isValidUtf8(name)) return "download";
    std::string out;
    for (size_t i = 0; i < name.size();) {
        auto start = i;
        auto c = static_cast<unsigned char>(name[i++]);
        char32_t cp = c < 128 ? c : c < 224 ? c & 31 : c < 240 ? c & 15 : c & 7;
        while (i < name.size() && (name[i] & 0xc0) == 0x80)
            cp = (cp << 6) | (name[i++] & 63);
        if (!unsafe(cp)) out += name.substr(start, i - start);
    }
    trimTail(out);
    auto pos = out.find_first_not_of(". ");
    if (pos == out.npos) return "download";
    if (out.starts_with("..") || out.starts_with(' ')) out.erase(0, pos);
    fitFilename(out);
    // Clipping the stem and trimming its tail can expose a device name.
    if (reserved(out)) {
        out.insert(0, 1, '_');
        fitFilename(out);
    }
    return out;
}

std::optional<std::string> dispositionFilename(std::string_view header) {
    if (!nuski::core::isValidUtf8(header)) return {};
    std::optional<std::string> fallback;
    while (!header.empty()) {
        bool quoted = false;
        std::string field;
        size_t i = 0;
        while (i < header.size()) {
            auto c = header[i++];
            if (!quoted && c == ';') break;
            if (c == '"')
                quoted = !quoted;
            else if (quoted && c == '\\' && i < header.size())
                field += header[i++];
            else
                field += c;
        }
        header.remove_prefix(i);
        auto eq = field.find('=');
        if (eq == field.npos || quoted) continue;
        std::string_view item(field);
        auto key = nuski::core::caseFold(trim(item.substr(0, eq)));
        auto value = trim(item.substr(eq + 1));
        if (key == "filename*") {
            auto decoded = extended(value);
            if (decoded && !decoded->empty()) return sanitizeFilename(*decoded);
        }
        if (key == "filename" && !value.empty()) fallback = sanitizeFilename(value);
    }
    return fallback;
}

Result<std::string> availableFilename(const fs::path& root, std::string_view name) {
    std::unordered_set<std::string> used;
    std::error_code ec;
    for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        auto u = it->path().filename().u8string();
        std::string_view s(reinterpret_cast<const char*>(u.data()), u.size());
        if (nuski::core::isValidUtf8(s)) used.insert(folded(s));
    }
    if (ec) return Error{ErrorCode::IoError, ec.value(), ec.message()};
    auto base = sanitizeFilename(name);
    auto candidate = base;
    for (size_t n = 1; used.contains(folded(candidate)); ++n)
        candidate = sanitizeFilename(fit(base, " (" + std::to_string(n) + ")"));
    return candidate;
}

Result<fs::path> safeJoinPath(const fs::path& root, std::string_view leaf) {
    Error bad{ErrorCode::PathUnsafe, 0, "Unsafe download path"};
    if (leaf.empty() || sanitizeFilename(leaf) != leaf) return bad;
    std::error_code ec;
    auto parent = fs::canonical(root, ec);
    if (ec || !fs::is_directory(parent, ec)) return bad;
    std::u8string component(leaf.begin(), leaf.end());
    auto path = parent / fs::path(component);
    if (path.parent_path() != parent) return bad;
#ifdef _WIN32
    auto attrs = GetFileAttributesW(path.c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) return bad;
#endif
    auto status = fs::symlink_status(path, ec);
    if (status.type() != fs::file_type::not_found && (ec || !fs::is_regular_file(status)))
        return bad;
    return path;
}
} // namespace fractureget
