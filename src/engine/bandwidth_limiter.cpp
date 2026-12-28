// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "bandwidth_limiter.h"

#include <algorithm>
#include <map>
#include <utility>

namespace fractureget {
namespace {
constexpr std::uint64_t tickMs = 50;
constexpr std::uint64_t ticksPerSecond = 1000 / tickMs;
} // namespace

BandwidthLimiter::BandwidthLimiter(SpeedLimitMode mode, std::uint64_t bytesPerSecond,
                                   std::uint64_t nowMs)
    : mode_(mode), manualRate_(bytesPerSecond),
      rate_(mode == SpeedLimitMode::Manual ? bytesPerSecond : 0), lastMs_(nowMs) {}

void BandwidthLimiter::resetBudget(std::uint64_t rate) {
    rate_ = rate;
    tokens_ = fraction_ = 0;
    for (auto& job : jobs_) {
        job.deficit = 0;
        for (auto& jet : job.jets)
            jet.deficit = 0;
    }
}

void BandwidthLimiter::setMode(SpeedLimitMode mode) {
    if (mode_ == mode) return;
    mode_ = mode;
    baseRtt_ = 0;
    resetBudget(mode == SpeedLimitMode::Manual ? manualRate_ : 0);
}

void BandwidthLimiter::setManualRate(std::uint64_t bytesPerSecond) {
    if (manualRate_ == bytesPerSecond) return;
    manualRate_ = bytesPerSecond;
    if (mode_ == SpeedLimitMode::Manual) resetBudget(manualRate_);
}

void BandwidthLimiter::setDemand(const JobId& job, std::uint32_t jet, std::uint64_t bytes,
                                 std::uint32_t priority) {
    if (job.empty() || !jet || jet > kMaxSplitsPerJob) return;
    auto j = std::find_if(jobs_.begin(), jobs_.end(), [&](const Job& item) { return item.id == job; });
    if (j == jobs_.end()) {
        if (!bytes) return;
        j = jobs_.insert(j, Job{job, {}, std::min(priority, 2u)});
    }
    auto& jets = j->jets;
    auto it = std::find_if(jets.begin(), jets.end(), [jet](const Jet& item) { return item.id == jet; });
    if (it == jets.end()) {
        if (bytes) jets.push_back({jet, bytes});
    } else if (bytes) {
        it->pending = bytes;
    } else {
        jets.erase(it);
        if (jets.empty()) jobs_.erase(j);
    }
}

std::vector<BandwidthGrant> BandwidthLimiter::advance(std::uint64_t nowMs) {
    std::vector<BandwidthGrant> grants;
    if (nowMs < lastMs_) return grants;
    if (mode_ == SpeedLimitMode::Unlimited || (mode_ == SpeedLimitMode::Automatic && !rate_)) {
        for (const auto& job : jobs_)
            for (const auto& jet : job.jets)
                grants.push_back({job.id, jet.id, jet.pending});
        jobs_.clear();
        lastMs_ = nowMs;
        return grants;
    }

    const auto elapsed = (nowMs - lastMs_) / tickMs;
    lastMs_ += elapsed * tickMs;
    // Cap stored credit at one second. Carry fractional bytes even at 1 B/s.
    const auto ticks = std::min(elapsed, ticksPerSecond);
    fraction_ += (rate_ % ticksPerSecond) * ticks;
    const auto credit = (rate_ / ticksPerSecond) * ticks + fraction_ / ticksPerSecond;
    fraction_ %= ticksPerSecond;
    tokens_ += std::min(rate_ - tokens_, credit);

    // Spend one job quantum across its jets. Preserve residual deficits when
    // the parent runs dry, and discard them when the corresponding queue empties.
    const auto quantum =
        std::max<std::uint64_t>(1, rate_ / ticksPerSecond / std::max<std::size_t>(1, jobs_.size()));
    // A delayed tick can cover multiple rounds. Keep first-service order and
    // own the keys since a completed job is removed during this loop.
    std::map<std::pair<JobId, std::uint32_t>, std::size_t> indices;
    while (tokens_ && !jobs_.empty()) {
        auto& job = jobs_.front();
        if (!job.deficit) {
            job.deficit = job.priority == 2   ? quantum * 2
                          : job.priority == 0 ? std::max<std::uint64_t>(1, quantum / 2)
                                              : quantum;
        }
        const auto share = std::max<std::uint64_t>(1, quantum / job.jets.size());
        while (tokens_ && job.deficit && !job.jets.empty()) {
            auto& jet = job.jets.front();
            if (!jet.deficit) jet.deficit = share;
            const auto amount = std::min({tokens_, job.deficit, jet.deficit, jet.pending});
            const auto [index, first] = indices.try_emplace({job.id, jet.id}, grants.size());
            if (first) grants.push_back({job.id, jet.id, 0});
            grants[index->second].bytes += amount;
            tokens_ -= amount;
            job.deficit -= amount;
            jet.deficit -= amount;
            jet.pending -= amount;
            if (!jet.pending)
                job.jets.pop_front();
            else if (!jet.deficit)
                job.jets.splice(job.jets.end(), job.jets, job.jets.begin());
        }
        if (job.jets.empty())
            jobs_.pop_front();
        else if (!job.deficit)
            jobs_.splice(jobs_.end(), jobs_, jobs_.begin());
    }
    return grants;
}

void BandwidthLimiter::sample(std::uint64_t bytesPerSecond, std::optional<std::uint32_t> rttMs) {
    if (mode_ != SpeedLimitMode::Automatic) return;
    if (!rttMs || !*rttMs) {
        if (!bytesPerSecond) return;
        // Reserve 15% of estimated capacity when delay measurements are unavailable.
        rate_ =
            std::max<std::uint64_t>(1, (bytesPerSecond / 100) * 85 + (bytesPerSecond % 100) * 85 / 100);
    } else {
        if (!baseRtt_ || *rttMs < baseRtt_) baseRtt_ = *rttMs;
        if (!rate_ && !bytesPerSecond) return;
        if (!rate_) rate_ = bytesPerSecond;
        // LEDBAT-lite: target 50 ms queueing, gradual probing below target,
        // proportional decrease (at most half per sample) above it.
        const auto delay = *rttMs - baseRtt_;
        if (delay > 50 && rate_ > 1) {
            const auto excess = std::min<std::uint32_t>(50, delay - 50);
            const auto drop = rate_ / 100 * excess + rate_ % 100 * excess / 100;
            rate_ -= std::max<std::uint64_t>(1, drop);
        } else if (delay < 50) {
            const auto gain = 50 - delay;
            const auto increase =
                std::max<std::uint64_t>(1, rate_ / 1000 * gain + (rate_ % 1000) * gain / 1000);
            rate_ += std::min(increase, std::numeric_limits<std::uint64_t>::max() - rate_);
        }
    }
    tokens_ = std::min(tokens_, rate_);
}

} // namespace fractureget
