// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "clipboard_monitor.h"
#include "core/url_utils.h"
namespace fractureget {
std::optional<std::string> ClipboardMonitor::poll(const nuski::window::Window &w,
                                                  std::string_view ext) {
    return observe(w.clipboardText(), ext);
}
std::optional<std::string> ClipboardMonitor::observe(std::string text,
                                                     std::string_view extensions) {
    if (text.size() > 16384) {
        previous_.clear();
        return {};
    }
    constexpr auto spaces = " \t\r\n\f\v";
    text.erase(0, text.find_first_not_of(spaces));
    if (!text.empty())
        text.erase(text.find_last_not_of(spaces) + 1);
    if (previous_ == text)
        return {};
    previous_ = std::move(text);
    auto ext = urlExtension(previous_);
    if (ext.empty())
        return {};
    while (!extensions.empty()) {
        auto end = extensions.find(';');
        auto part = extensions.substr(0, end);
        if (part.starts_with('.'))
            part.remove_prefix(1);
        std::string key(part);
        for (auto &c : key)
            if (c >= 'A' && c <= 'Z')
                c += 32;
        if (key == ext) {
            if (auto url = downloadUrl(previous_))
                return url->toString();
        }
        if (end == std::string_view::npos)
            break;
        extensions.remove_prefix(end + 1);
    }
    return {};
}
} // namespace fractureget
