// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <fg/types.h>
#include <list>

namespace fractureget {

struct BandwidthGrant {
    JobId job;
    std::uint32_t jet;
    std::uint64_t bytes;
};

// Single-strand pull scheduler. Rates are bytes/s, clock is monotonic ms.
// Replace each jet's outstanding demand (zero cancels). Grants consume it.
class BandwidthLimiter {
  public:
    explicit BandwidthLimiter(SpeedLimitMode mode, std::uint64_t bytesPerSecond = 0,
                              std::uint64_t nowMs = 0);
    // Keep pending demand across mode changes. Automatic starts unthrottled
    // until throughput is known. Manual retains its configured rate.
    void setMode(SpeedLimitMode mode);
    void setManualRate(std::uint64_t bytesPerSecond);
    void setDemand(const JobId& job, std::uint32_t jet, std::uint64_t bytes,
                   std::uint32_t priority = 1);
    [[nodiscard]] std::vector<BandwidthGrant> advance(std::uint64_t nowMs);
    // Pass estimated link throughput without RTT for adaptive fallback.
    void sample(std::uint64_t bytesPerSecond, std::optional<std::uint32_t> rttMs = {});
    [[nodiscard]] std::uint64_t rate() const { return rate_; }

  private:
    struct Jet {
        std::uint32_t id;
        std::uint64_t pending;
        std::uint64_t deficit{};
    };
    struct Job {
        JobId id;
        std::list<Jet> jets;
        std::uint32_t priority{1};
        std::uint64_t deficit{};
    };
    void resetBudget(std::uint64_t rate);
    std::list<Job> jobs_;
    SpeedLimitMode mode_;
    std::uint64_t manualRate_;
    std::uint64_t rate_;
    std::uint64_t lastMs_;
    std::uint64_t tokens_{};
    std::uint64_t fraction_{};
    std::uint32_t baseRtt_{};
};

} // namespace fractureget
