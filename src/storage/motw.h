// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <string_view>

namespace fractureget {
class FileSink;
// Apply before scanning or opening. Throws if the OS cannot mark the file.
void markDownloaded(FileSink& file, std::string_view origin);
} // namespace fractureget
