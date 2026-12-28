// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "appearance.h"

#include <array>
#include <optional>

namespace fractureget {
namespace {
using nuski::Color;
using nuski::Theme;
using nuski::ThemeTokens;
using nuski::ui::ButtonStylePreset;
using nuski::ui::InterfaceStyle;
using nuski::ui::UiDensity;

constexpr Color rgb(std::uint32_t hex) noexcept {
    return {static_cast<std::uint8_t>(hex >> 16), static_cast<std::uint8_t>(hex >> 8),
            static_cast<std::uint8_t>(hex)};
}

Color translucent(Color color, std::uint8_t alpha) noexcept {
    color.a = alpha;
    return color;
}

Theme lightPreset(const std::string &name) noexcept {
    if (name == "paper")
        return Theme::Paper;
    if (name == "sage")
        return Theme::Sage;
    if (name == "amber")
        return Theme::Amber;
    return Theme::Daylight;
}

Theme darkPreset(const std::string &name) noexcept {
    if (name == "graphite")
        return Theme::Graphite;
    if (name == "nord")
        return Theme::Nord;
    if (name == "solarized_dark")
        return Theme::SolarizedDark;
    return Theme::Midnight;
}

nuski::SystemPalette paletteFromInfo(const nuski::window::SystemThemeInfo &info) noexcept {
    return {info.dark,       info.windowBg,      info.surfaceBg, info.text,
            info.muted,      info.accent,        info.windowText, info.button,
            info.buttonText, info.alternateBase, info.linkVisited};
}

std::optional<Color> accentTarget(const std::string &name,
                                  const nuski::window::SystemThemeInfo &info) noexcept {
    if (name == "system")
        return info.accent;
    if (name == "blue")
        return rgb(0x2563EB);
    if (name == "teal")
        return rgb(0x0F766E);
    if (name == "emerald")
        return rgb(0x059669);
    if (name == "amber")
        return rgb(0xD97706);
    if (name == "coral")
        return rgb(0xE15A4F);
    if (name == "violet")
        return rgb(0x7C3AED);
    return std::nullopt;
}

void applyAccent(ThemeTokens &tokens, Color target) {
    const std::array surfaces{tokens.window,         tokens.surface,
                              tokens.surfaceRaised,  tokens.surfaceSunken,
                              tokens.surfaceHover,   tokens.surfacePressed};
    tokens.accent = nuski::ensureContrastOnAll(target, surfaces, 4.5);
    tokens.onAccent = nuski::ensureContrast(nuski::readableText(tokens.accent), tokens.accent, 4.5);
    const auto hover = nuski::blend(translucent(tokens.onAccent, 18), tokens.accent);
    const auto pressed = nuski::blend(translucent(tokens.onAccent, 30), tokens.accent);
    tokens.accentHover = nuski::ensureContrast(hover, tokens.onAccent, 4.5);
    tokens.accentPressed = nuski::ensureContrast(pressed, tokens.onAccent, 4.5);
    tokens.focusRing = tokens.accent;
    tokens.selection = nuski::blend(translucent(tokens.accent, 72), tokens.surface);
    tokens.onSelection =
        nuski::ensureContrast(nuski::readableText(tokens.selection), tokens.selection, 4.5);
    tokens.link = tokens.accent;
    const auto linkHover = nuski::blend(translucent(tokens.text, 42), tokens.link);
    tokens.linkHover = nuski::ensureContrastOnAll(linkHover, surfaces, 4.5);
}

void enforceTextFloors(ThemeTokens &tokens) {
    tokens.textSecondary = nuski::ensureContrast(tokens.textSecondary, tokens.surface, 5.5);
    tokens.textMuted = nuski::ensureContrast(tokens.textMuted, tokens.surface, 5.5);
    tokens.textDisabled = nuski::ensureContrast(tokens.textDisabled, tokens.surface, 5.0);
}
} // namespace

ThemeTokens resolveThemeTokens(const AppSettings &settings,
                               const nuski::window::SystemThemeInfo &systemInfo) {
    const bool dark = settings.themeMode == "dark" ||
                      (settings.themeMode != "light" && systemInfo.dark);
    const auto &preset = dark ? settings.darkTheme : settings.lightTheme;
    ThemeTokens tokens;
    if (preset == "native" && systemInfo.dark == dark)
        tokens = nuski::themeTokensFromPalette(paletteFromInfo(systemInfo));
    else if (preset == "native")
        tokens = nuski::themeTokens(dark ? Theme::Midnight : Theme::Daylight);
    else
        tokens = nuski::themeTokens(dark ? darkPreset(preset) : lightPreset(preset));
    if (settings.accentColor != "default")
        if (auto target = accentTarget(settings.accentColor, systemInfo))
            applyAccent(tokens, *target);
    enforceTextFloors(tokens);
    return tokens;
}

nuski::ui::ThemeStyle resolveThemeStyle(const AppSettings &settings) {
    nuski::ui::ThemeStyle style;
    if (settings.buttonStyle == "modern_flat")
        style.buttonStyle = ButtonStylePreset::ModernFlat;
    else if (settings.buttonStyle == "soft")
        style.buttonStyle = ButtonStylePreset::Soft;
    else if (settings.buttonStyle == "pill")
        style.buttonStyle = ButtonStylePreset::Pill;
    else if (settings.buttonStyle == "square")
        style.buttonStyle = ButtonStylePreset::Square;
    else if (settings.buttonStyle == "outline")
        style.buttonStyle = ButtonStylePreset::Outline;
    else if (settings.buttonStyle == "compact")
        style.buttonStyle = ButtonStylePreset::Compact;
    else
        style.buttonStyle = ButtonStylePreset::Classic;

    if (settings.interfaceStyle == "sculpted")
        style.interfaceStyle = InterfaceStyle::Sculpted;
    else if (settings.interfaceStyle == "flat")
        style.interfaceStyle = InterfaceStyle::Flat;
    else if (settings.interfaceStyle == "minimal")
        style.interfaceStyle = InterfaceStyle::Minimal;
    else if (settings.interfaceStyle == "high_contrast")
        style.interfaceStyle = InterfaceStyle::HighContrast;
    else if (settings.interfaceStyle == "desktop")
        style.interfaceStyle = InterfaceStyle::Desktop;
    else
        style.interfaceStyle = InterfaceStyle::Standard;

    if (settings.uiDensity == "comfortable")
        style.density = UiDensity::Comfortable;
    else if (settings.uiDensity == "compact" ||
             (settings.uiDensity == "standard" && settings.compactDesktop))
        style.density = UiDensity::Compact;
    else
        style.density = UiDensity::Standard;
    return style;
}

nuski::window::SystemThemeInfo systemThemeInfoFromTokens(const ThemeTokens &tokens) {
    nuski::window::SystemThemeInfo info;
    info.dark = nuski::relativeLuminance(tokens.surface) < 0.5;
    info.windowBg = tokens.window;
    info.surfaceBg = tokens.surface;
    info.text = tokens.text;
    info.muted = tokens.textMuted;
    info.accent = tokens.accent;
    info.windowText = tokens.windowText;
    info.button = tokens.button;
    info.buttonText = tokens.buttonText;
    info.alternateBase = tokens.alternateBase;
    info.linkVisited = tokens.linkVisited;
    return info;
}
} // namespace fractureget
