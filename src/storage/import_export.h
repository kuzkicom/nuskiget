// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include "catalog_store.h"
#include <fg/types.h>
#include <span>

namespace fractureget::ImportExport {
std::string exportUrl(std::string_view text);
void prepareRows(Catalog& rows);
void saveDatabase(const std::filesystem::path& file, Catalog rows);
Catalog openDatabase(const std::filesystem::path& file);
std::vector<std::string> importList(const std::filesystem::path& file);
void exportList(const std::filesystem::path& file, std::span<const JobRecord> jobs);
void exportReport(const std::filesystem::path& file, std::span<const JobRecord> jobs);
void writeJobLog(const std::filesystem::path& file, std::span<const LogEntry> entries);
std::vector<JobRecord> importLocal(std::span<const std::filesystem::path> paths);
} // namespace fractureget::ImportExport
