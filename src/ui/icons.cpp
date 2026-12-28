// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "icons.h"
#include <map>
namespace fractureget {
std::string statusText(JobStatus status) {
    static constexpr std::string_view names[]{
        "Queued",    "Probing",   "Downloading", "Pausing",   "Paused", "Retry wait",
        "Scheduled", "Verifying", "Finalizing",  "Completed", "Error",  "Deleted"};
    auto i = static_cast<unsigned>(status);
    return i < std::size(names) ? std::string(names[i]) : "Unknown";
}
std::string resumeText(ResumeSupport r) {
    return r == ResumeSupport::Supported     ? "Yes"
           : r == ResumeSupport::Unsupported ? "No"
                                             : "Unknown";
}
std::string iconSvg(std::string_view key) {
    static const std::map<std::string_view, std::string_view> paths{
        {"new", "M10 3H14V10H21V14H14V21H10V14H3V10H10Z"},
        {"batch",
         "M2 2H10V10H2Z M14 2H22V10H14Z M2 14H10V22H2Z M16 13H19V16H22V19H19V22H16V19H13V16H16Z"},
        {"start", "M6 3L21 12L6 21Z"},
        {"Pausing", "M3 4H8V17H3Z M12 4H17V12H12Z M11 20H14V23H11Z M18 20H21V23H18Z"},
        {"Retry wait", "M2 3L6 7L10 3V12H1L4 9Z M11 4H21V20H4V15H8V17H18V7H11Z"},
        {"Verifying", "M12 1L22 5V13L12 23L2 13V5Z M5 10L10 16L19 8L17 6L10 12L7 8Z"},
        {"Finalizing", "M3 2H6V22H3Z M7 3H22L18 8L22 13H7Z"},
        {"Unknown", "M5 3H19V12L14 15V17H10V13L15 10V7H9V10H5Z M10 19H14V23H10Z"},
        {"Paused", "M5 4H10V20H5Z M14 4H19V20H14Z"},
        {"Deleted", "M4 7H20L18 22H6Z M2 3H9V1H15V3H22V5H2Z"},
        {"Queued", "M3 4H21V7H3Z M3 10H18V13H3Z M3 16H14V19H3Z"},
        {"Probing", "M2 3H16V15H15L22 21L19 23L11 15H2Z M5 6V12H13V6Z"},
        {"Downloading", "M9 2H15V11H21L12 19L3 11H9Z M3 20H21V23H3Z"},
        {"Scheduled", "M3 3H21V21H3Z M6 6V18H18V6Z M10 7H13V11H16V14H10Z"},
        {"Completed", "M2 12L5 9L10 14L19 4L22 7L10 20Z"},
        {"No", "M3 6L6 3L12 9L18 3L21 6L15 12L21 18L18 21L12 15L6 21L3 18L9 12Z"},
        {"Error", "M9 2H15L14 15H10Z M10 18H14V22H10Z"},
        {"options", "M2 5H8V3H12V5H22V8H12V10H8V8H2Z M2 15H14V13H18V15H22V18H18V20H14V18H2Z"},
        {"site", "M2 3H22V17H14V20H18V22H6V20H10V17H2Z M5 6V14H19V6Z"},
        {"properties", "M4 3H20V21H4Z M7 7V10H17V7Z M7 13V16H15V13Z"},
        {"folder", "M2 4H10L13 7H22V20H2Z"}};
    if (key == "Yes")
        key = "Completed";
    if (key == "pause")
        key = "Paused";
    if (key == "delete")
        key = "Deleted";
    auto it = paths.find(key);
    return "<svg viewBox=\"0 0 24 24\"><path fill=\"#1364a3\" d=\"" +
           std::string(it == paths.end() ? paths.at("folder") : it->second) + "\"/></svg>";
}
nuski::gfx::MaskImage iconMask(std::string_view key, unsigned px) {
    return nuski::gfx::rasterizeSvgMask(iconSvg(key), px, px).value_or(nuski::gfx::MaskImage{});
}
nuski::gfx::Image trayImage() {
    nuski::gfx::Image image{32, 32, {}};
    for (int y = 0; y < 32; ++y)
        for (int x = 0; x < 32; ++x) {
            bool arrow = (x >= 13 && x <= 18 && y >= 5 && y <= 17) ||
                         (y >= 14 && y <= 22 && x >= y - 7 && x <= 38 - y) ||
                         (y >= 24 && y <= 26 && x >= 6 && x <= 25);
            auto &p = image.pixels;
            if (arrow)
                p.insert(p.end(), {255, 255, 255, 255});
            else
                p.insert(p.end(), {12, 85, 154, 255});
        }
    return image;
}
} // namespace fractureget
