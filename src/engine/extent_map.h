// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <fg/types.h>
#include <span>

namespace fractureget {

struct ExtentRevoke {
    std::uint64_t epoch;
};

// Single supervisor strand. Leases are snapshots: always check submit() before
// enqueueing a write, since splitPlus can shorten the unsubmitted tail.
class ExtentMap {
  public:
    explicit ExtentMap(std::uint64_t size, std::uint64_t minSegment = kDefaultMinSegmentBytes);
    [[nodiscard]] std::span<const Extent> extents() const { return parts_; }
    [[nodiscard]] bool complete() const;
    [[nodiscard]] bool validateInvariants() const;

    [[nodiscard]] std::optional<Extent> lease(std::uint32_t jet);
    [[nodiscard]] std::optional<Extent> splitPlus(std::uint32_t jet);
    [[nodiscard]] bool submit(std::uint64_t epoch, std::uint64_t begin, std::uint64_t end);
    // Cumulative contiguous disk completion, never a sparse high-water mark.
    [[nodiscard]] bool markWritten(std::uint64_t epoch, std::uint64_t written);

    // Queue the returned barrier after all submitted writes on the file FIFO.
    [[nodiscard]] std::optional<ExtentRevoke> splitMinus(std::uint64_t epoch);
    // Rates indexed by jet - 1. After acknowledgement the idle jet can lease.
    [[nodiscard]] std::optional<ExtentRevoke>
    steal(const std::array<std::uint64_t, kMaxSplitsPerJob>& bytesPerSecond);
    [[nodiscard]] bool onRevoked(std::uint64_t epoch, std::uint64_t written);
    // Hydrate durable sealed spans recovered from a .fgm sidecar before leasing.
    [[nodiscard]] bool
    restoreSealed(std::span<const std::pair<std::uint64_t, std::uint64_t>> sealed);

    // Rewind the network request for read-back comparison only. The first
    // writable offset remains submitted, even when comparing a sealed prefix.
    [[nodiscard]] std::optional<std::uint64_t>
    rewindForRollback(std::uint64_t epoch, std::uint64_t bytes = kDefaultRollbackBytes) const;
    [[nodiscard]] bool finishUnknown(std::uint64_t epoch);

    // Call after syncing data and sidecar for the current written frontiers.
    // Recovery requires the old disk executor to have stopped completely.
    void markDurable();
    void recoverAfterCrash();

  private:
    std::vector<Extent> parts_;
    std::vector<Extent> checkpoint_;
    std::uint64_t size_;
    std::uint64_t minSegment_;
    std::uint64_t nextEpoch_{1};

    bool available(std::uint32_t jet) const;
    std::size_t reservedSize() const;
    Extent* find(std::uint64_t epoch);
    void release(std::size_t index);
    void coalesce();
};

} // namespace fractureget
