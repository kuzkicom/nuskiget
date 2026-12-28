// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "url_utils.h"

#include <charconv>

namespace fractureget {
namespace {
void lower(std::string& s) {
    for (auto& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 'a' - 'A');
}
} // namespace

std::optional<nuski::core::Url> downloadUrl(std::string_view text) {
    auto url = nuski::core::Url::parse(text);
    if (!url || !url->hasAuthority || url->host.empty()) return {};
    lower(url->scheme);
    if (url->scheme != "http" && url->scheme != "https" && url->scheme != "ftp" &&
        url->scheme != "ftps")
        return {};
    if (url->port) {
        auto& p = *url->port;
        unsigned n = 0;
        auto [ptr, ec] = std::from_chars(p.data(), p.data() + p.size(), n);
        if (ec != std::errc{} || ptr != p.data() + p.size() || n == 0 || n > 65535) return {};
    }
    lower(url->host);
    url->userinfo.reset();
    return url;
}

std::string urlExtension(std::string_view text) {
    auto url = downloadUrl(text);
    if (!url) return {};
    const auto& path = url->path;
    auto leaf = nuski::core::Url::percentDecode(path.substr(path.rfind('/') + 1));
    if (!leaf) return {};
    auto dot = leaf->rfind('.');
    if (!dot || dot == std::string::npos) return {};
    auto ext = leaf->substr(dot + 1);
    if (ext.find_first_of("/\\:\0", 0, 4) != std::string::npos) return {};
    lower(ext);
    return ext;
}
} // namespace fractureget
