// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <fg/types.h>
#include <chrono>
#include <ctime>
#include <span>

namespace fractureget {

class Scheduler {
  public:
    // Caller supplies the local civil clock, including tm_wday (Sunday = 0).
    static bool isOpen(const ScheduleConfig& config, const std::tm& local);
    // Start through the normal admission queue. Drain Pausing jobs through
    // their barriers before returning them to Scheduled.
    static void evaluate(const ScheduleConfig& config, const std::tm& local, std::span<JobRecord> jobs);

    // Position is zero-based in queueOrder. Never permute the UI's records.
    static bool move(std::span<JobRecord> jobs, const JobId& id, std::size_t position);
    // Return the delay until the next attempt, or no delay on terminal failure.
    [[nodiscard]] static std::optional<std::chrono::seconds>
    retry(std::span<JobRecord> jobs, const JobId& id, bool madeProgress, const AppSettings& settings);
};

} // namespace fractureget
