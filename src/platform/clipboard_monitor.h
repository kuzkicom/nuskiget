// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <nuski/window/window.h>
namespace fractureget {
class ClipboardMonitor {
    std::string previous_;

  public:
    std::optional<std::string> poll(const nuski::window::Window &, std::string_view extensions);
    std::optional<std::string> observe(std::string text, std::string_view extensions);
};
} // namespace fractureget
