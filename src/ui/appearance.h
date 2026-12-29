// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <ng/types.h>
#include <nuski/core/theme.h>
#include <nuski/ui/theme_style.h>
#include <nuski/window/window.h>

namespace nuskiget {

[[nodiscard]] nuski::ThemeTokens resolveThemeTokens(
    const AppSettings &settings, const nuski::window::SystemThemeInfo &systemInfo);
[[nodiscard]] nuski::ui::ThemeStyle resolveThemeStyle(const AppSettings &settings);
[[nodiscard]] nuski::window::SystemThemeInfo systemThemeInfoFromTokens(
    const nuski::ThemeTokens &tokens);

} // namespace nuskiget
