// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "scheduler.h"

#include <algorithm>

namespace fractureget {
namespace {

// A missing decision must not trigger the closing-window transition.
std::optional<bool> windowOpen(const ScheduleConfig& config, const std::tm& local) {
    if (!config.enabled || local.tm_wday < 0 || local.tm_wday > 6 || local.tm_hour < 0 ||
        local.tm_hour > 23 || local.tm_min < 0 || local.tm_min > 59 || local.tm_sec < 0 ||
        local.tm_sec > 60 || config.startHour > 23 || config.startMinute > 59 ||
        (config.stopEnabled && (config.stopHour > 23 || config.stopMinute > 59)))
        return {};
    const int day = (local.tm_wday + 6) % 7;
    const int time = local.tm_hour * 60 + local.tm_min;
    const int start = config.startHour * 60 + config.startMinute;
    const int stop = config.stopEnabled ? config.stopHour * 60 + config.stopMinute : 1440;
    if (start <= stop) return config.weekdays[day] && start <= time && time < stop;
    return (config.weekdays[day] && time >= start) || (config.weekdays[(day + 6) % 7] && time < stop);
}
} // namespace

bool Scheduler::isOpen(const ScheduleConfig& config, const std::tm& local) {
    return windowOpen(config, local).value_or(false);
}

void Scheduler::evaluate(const ScheduleConfig& config, const std::tm& local,
                         std::span<JobRecord> jobs) {
    const auto open = windowOpen(config, local);
    if (!open.has_value()) return;
    for (auto& job : jobs) {
        if (*open && job.status == JobStatus::Scheduled) {
            job.startMode = StartMode::Scheduled;
            job.status = JobStatus::Queued;
        } else if (!*open && config.stopEnabled && job.startMode == StartMode::Scheduled) {
            if (job.status == JobStatus::Downloading || job.status == JobStatus::Probing)
                job.status = JobStatus::Pausing;
            else if (job.status == JobStatus::Queued || job.status == JobStatus::RetryWait)
                job.status = JobStatus::Scheduled;
        }
    }
}

bool Scheduler::move(std::span<JobRecord> jobs, const JobId& id, std::size_t position) {
    std::vector<JobRecord*> order;
    order.reserve(jobs.size());
    JobRecord* target = nullptr;
    for (auto& job : jobs) {
        if (job.id == id)
            target = &job;
        else
            order.push_back(&job);
    }
    if (!target) return false;
    std::sort(order.begin(), order.end(), [](const auto* a, const auto* b) {
        if (a->queueOrder != b->queueOrder) return a->queueOrder < b->queueOrder;
        return a->id < b->id;
    });
    order.insert(order.begin() + std::min(position, order.size()), target);
    for (std::size_t i = 0; i < order.size(); ++i)
        order[i]->queueOrder = i;
    return true;
}

std::optional<std::chrono::seconds> Scheduler::retry(std::span<JobRecord> jobs, const JobId& id,
                                                     bool madeProgress, const AppSettings& settings) {
    const auto it =
        std::find_if(jobs.begin(), jobs.end(), [&](const JobRecord& job) { return job.id == id; });
    if (it == jobs.end()) return {};
    auto& job = *it;
    constexpr auto maxCount = std::numeric_limits<std::uint32_t>::max();
    if (madeProgress)
        job.emptyRetryCount = 0;
    else if (job.emptyRetryCount < maxCount)
        ++job.emptyRetryCount;
    if ((settings.stopAfter99EmptyTries && job.emptyRetryCount >= 99) ||
        (!settings.alwaysRetry && job.retryCount >= settings.maxRetries)) {
        job.status = JobStatus::Error;
        return {};
    }
    if (job.retryCount < maxCount) ++job.retryCount;
    job.status = JobStatus::RetryWait;
    if (settings.moveToBottomAfter10Retries && job.retryCount % 10 == 0) move(jobs, id, jobs.size());
    // Exponential backoff capped at one hour. Bound the shift before multiplying.
    const auto shift = std::min<std::uint32_t>(job.retryCount - 1, 12);
    const auto seconds = static_cast<std::uint64_t>(settings.retryDelaySec) << shift;
    return std::chrono::seconds(std::min<std::uint64_t>(seconds, 3600));
}

} // namespace fractureget
