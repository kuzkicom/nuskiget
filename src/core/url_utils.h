// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <nuski/core/url.h>

namespace fractureget {
// Returned URLs are normalized for download and have no authority credentials.
std::optional<nuski::core::Url> downloadUrl(std::string_view text);
std::string urlExtension(std::string_view text);
} // namespace fractureget
