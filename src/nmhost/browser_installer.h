// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace fractureget::nmhost {

enum class Browser { Chrome, Chromium, Edge, Brave, Firefox };

class BrowserInstaller {
public:
    static std::string hostName();
    static std::vector<std::string> pinnedChromiumOrigins();
    static std::vector<std::string> pinnedFirefoxExtensions();

    static std::string chromiumManifest(const std::filesystem::path& hostExecutable,
                                        const std::vector<std::string>& allowedOrigins = {});
    static std::string firefoxManifest(const std::filesystem::path& hostExecutable,
                                       const std::vector<std::string>& allowedExtensions = {});

    // A non-empty rootOverride substitutes for the user's home directory. It is
    // intentionally independent of platform-specific environment variables so
    // installation can be verified in a temporary test root.
    static std::filesystem::path manifestDirectory(
        Browser browser, const std::filesystem::path& rootOverride = {});
    static std::filesystem::path manifestPath(Browser browser,
                                              const std::filesystem::path& rootOverride = {});

    static bool install(Browser browser, const std::filesystem::path& hostExecutable,
                        std::string* error = nullptr, const std::filesystem::path& rootOverride = {});
    static bool uninstall(Browser browser, std::string* error = nullptr,
                          const std::filesystem::path& rootOverride = {});
    static bool verify(Browser browser, const std::filesystem::path& hostExecutable,
                       std::string* error = nullptr, const std::filesystem::path& rootOverride = {});
};

} // namespace fractureget::nmhost
