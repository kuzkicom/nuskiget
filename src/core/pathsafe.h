// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <fg/result.h>
#include <filesystem>

namespace fractureget {
std::optional<std::string> dispositionFilename(std::string_view header);
std::string sanitizeFilename(std::string_view name);
Result<std::string> availableFilename(const std::filesystem::path& root, std::string_view name);
// Only one already-safe component is allowed beneath the trusted directory.
Result<std::filesystem::path> safeJoinPath(const std::filesystem::path& root,
                                           std::string_view leaf);
} // namespace fractureget
