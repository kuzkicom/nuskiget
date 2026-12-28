// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <nuski/core/json.h>
#include <filesystem>
#include <future>
#include <memory>

namespace fractureget {
// JSON object rows keyed by collection/id, including settings, dock and columns.
using Catalog = nuski::core::JsonValue::Object;
struct FinalizeIntent {
    std::string jobId, stagingPath, finalPath;
    bool operator==(const FinalizeIntent&) const = default;
};

class CatalogStore {
  public:
    explicit CatalogStore(std::filesystem::path directory = {}, bool dailyAutoBackup = true);
    ~CatalogStore();
    std::future<void> put(Catalog rows);
    std::future<void> erase(std::string key);
    std::future<Catalog> snapshot();
    // Journal before rename. On startup let the supervisor reconcile the
    // two paths before atomically committing the job and clearing the intent.
    std::future<void> beginFinalize(FinalizeIntent intent);
    std::future<std::vector<FinalizeIntent>> pendingFinalizations();
    std::future<void> finishFinalize(std::string jobId, nuski::core::JsonValue job);
    std::future<void> save(std::filesystem::path file);
    std::future<void> open(std::filesystem::path file);
    // Keep existing rows on a key collision.
    std::future<void> merge(std::filesystem::path file);
    std::future<bool> backupDaily();
    std::future<void> setDailyBackup(bool enabled);

  private:
    struct Worker;
    std::unique_ptr<Worker> worker_;
};
} // namespace fractureget
