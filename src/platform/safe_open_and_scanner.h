// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <filesystem>
#include <nuski/core/process.h>
namespace nuski::desktop {
class DbusSession;
}
namespace fractureget {
struct SafeOpen {
    static bool allowsAutoOpen(const std::filesystem::path &);
    static bool open(const std::filesystem::path &, bool automatic,
                     nuski::desktop::DbusSession *bus = nullptr);
};
struct VirusScanner {
    static bool allowedProgram(const std::filesystem::path &);
    static std::optional<nuski::core::Arguments> arguments(std::string_view pattern,
                                                           const std::filesystem::path &file);
    // Run on a worker after the download has been closed and marked.
    static bool scan(const std::filesystem::path &program, std::string_view pattern,
                     const std::filesystem::path &file);
};
bool requestShutdown();
} // namespace fractureget
