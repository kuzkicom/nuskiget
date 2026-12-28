// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "extent_map.h"

#include <algorithm>

namespace fractureget {
namespace {
using enum ExtentState;

Extent vacant(std::uint64_t begin, std::uint64_t end) { return {begin, end, begin, begin, begin}; }

bool active(const Extent& part) { return part.state == Leased || part.state == Revoking; }
} // namespace

ExtentMap::ExtentMap(std::uint64_t size, std::uint64_t minSegment)
    : size_(size), minSegment_(std::max(minSegment, kMinSegmentFloorBytes)) {
    parts_.reserve(kMaxFragmentsPerJob);
    if (size) parts_.push_back(vacant(0, size));
    checkpoint_ = parts_;
}

bool ExtentMap::complete() const {
    return size_ == 0 || (parts_.size() == 1 && parts_.front().state == Sealed);
}

bool ExtentMap::available(std::uint32_t jet) const {
    return nextEpoch_ && jet && jet <= kMaxSplitsPerJob &&
           std::none_of(parts_.begin(), parts_.end(),
                        [jet](const auto& e) { return e.ownerJet == jet; });
}

Extent* ExtentMap::find(std::uint64_t epoch) {
    if (epoch) {
        for (auto& e : parts_)
            if (e.epoch == epoch) return &e;
    }
    return nullptr;
}

// Budget for a partial completion at every active lease. A sealed left
// neighbor can absorb that prefix even at the fragment limit.
std::size_t ExtentMap::reservedSize() const {
    auto count = parts_.size();
    for (std::size_t i = 0; i < parts_.size(); ++i) {
        if (active(parts_[i]) && (!i || parts_[i - 1].state != Sealed)) ++count;
    }
    return count;
}

std::optional<Extent> ExtentMap::lease(std::uint32_t jet) {
    if (!available(jet)) return {};
    const bool full = reservedSize() >= kMaxFragmentsPerJob;
    Extent* best = nullptr;
    for (std::size_t i = 0; i < parts_.size(); ++i) {
        auto& e = parts_[i];
        if (e.state != Free || (full && (!i || parts_[i - 1].state != Sealed))) continue;
        if (!best || e.end - e.submitted > best->end - best->submitted) best = &e;
    }
    if (!best) return {};
    best->state = Leased;
    best->ownerJet = jet;
    best->epoch = nextEpoch_++;
    return *best;
}

std::optional<Extent> ExtentMap::splitPlus(std::uint32_t jet) {
    if (size_ == kUnknownSize || !available(jet) || reservedSize() + 2 > kMaxFragmentsPerJob) return {};
    std::uint64_t largest = 0;
    std::uint64_t cut = 0;
    auto best = parts_.end();
    for (auto it = parts_.begin(); it != parts_.end(); ++it) {
        const auto length = it->end - it->submitted;
        if (it->state != Leased || length <= largest || length / 2 < minSegment_) continue;
        const auto mid = it->submitted + length / 2;
        auto aligned = mid - mid % kMinSegmentFloorBytes;
        if (aligned < it->submitted + minSegment_) {
            if (it->end - aligned < kMinSegmentFloorBytes) continue;
            aligned += kMinSegmentFloorBytes;
        }
        if (it->end - aligned < minSegment_) continue;
        best = it;
        largest = length;
        cut = aligned;
    }
    if (!largest) return {};
    auto tail = vacant(cut, best->end);
    best->end = cut;
    tail.ownerJet = jet;
    tail.epoch = nextEpoch_++;
    tail.state = Leased;
    parts_.insert(best + 1, tail);
    return tail;
}

bool ExtentMap::submit(std::uint64_t epoch, std::uint64_t begin, std::uint64_t end) {
    auto* e = find(epoch);
    if (!e || e->state != Leased || begin != e->submitted || end <= begin || end > e->end ||
        end == kUnknownSize)
        return false;
    e->submitted = end;
    return true;
}

bool ExtentMap::markWritten(std::uint64_t epoch, std::uint64_t written) {
    auto* e = find(epoch);
    if (!e || written < e->written || written > e->submitted) return false;
    e->written = written;
    if (written == e->end && e->state == Leased) release(e - parts_.data());
    return true;
}

std::optional<ExtentRevoke> ExtentMap::splitMinus(std::uint64_t epoch) {
    auto* e = find(epoch);
    if (!e || e->state != Leased) return {};
    e->state = Revoking;
    return ExtentRevoke{epoch};
}

std::optional<ExtentRevoke>
ExtentMap::steal(const std::array<std::uint64_t, kMaxSplitsPerJob>& bytesPerSecond) {
    if (size_ == kUnknownSize) return {};
    long double slowest = 0;
    std::uint64_t victim = 0;
    for (const auto& e : parts_) {
        if (e.state != Leased || e.submitted == e.end) continue;
        const auto rate = bytesPerSecond[e.ownerJet - 1];
        const auto eta = rate ? static_cast<long double>(e.end - e.submitted) / rate
                              : std::numeric_limits<long double>::infinity();
        if (eta > slowest) {
            slowest = eta;
            victim = e.epoch;
        }
    }
    return splitMinus(victim);
}

bool ExtentMap::onRevoked(std::uint64_t epoch, std::uint64_t written) {
    auto* e = find(epoch);
    if (!e || e->state != Revoking || written < e->written || written > e->submitted) return false;
    e->written = written;
    release(e - parts_.data());
    return true;
}

void ExtentMap::release(std::size_t index) {
    auto& e = parts_[index];
    e.epoch = e.ownerJet = 0;
    e.submitted = e.written;
    e.state = Free;
    if (size_ == kUnknownSize) return;
    if (e.written > e.begin) {
        e.state = Sealed;
        if (e.written < e.end) {
            const auto rest = vacant(e.written, e.end);
            e.end = e.written;
            if (index && parts_[index - 1].state == Sealed) {
                auto& left = parts_[index - 1];
                if (left.durable == left.end) left.durable = e.durable;
                left.end = left.submitted = left.written = e.end;
                e = rest;
            } else {
                parts_.insert(parts_.begin() + index + 1, rest);
            }
        }
    }
    coalesce();
}

void ExtentMap::coalesce() {
    std::size_t count = 0;
    for (const auto& e : parts_) {
        if (count && !active(e) && parts_[count - 1].state == e.state) {
            auto& left = parts_[count - 1];
            // A merged frontier describes only the contiguous durable prefix.
            // checkpoint_ retains any durable islands for crash recovery.
            if (e.state == Sealed) {
                if (left.durable == left.end) left.durable = e.durable;
                left.submitted = left.written = e.end;
            }
            left.end = e.end;
        } else {
            parts_[count++] = e;
        }
    }
    parts_.resize(count);
}

std::optional<std::uint64_t> ExtentMap::rewindForRollback(std::uint64_t epoch,
                                                          std::uint64_t bytes) const {
    std::uint64_t floor = 0;
    for (const auto& e : parts_) {
        if (e.state == Leased && e.epoch == epoch && e.submitted == e.written)
            return e.written - std::min(bytes, e.written - floor);
        if (e.state != Sealed) floor = e.end;
    }
    return {};
}

bool ExtentMap::finishUnknown(std::uint64_t epoch) {
    auto* e = find(epoch);
    if (size_ != kUnknownSize || !e || e->state != Leased || e->submitted != e->written) return false;
    size_ = e->end = e->written;
    if (size_)
        release(0);
    else
        parts_.clear();
    return true;
}

void ExtentMap::markDurable() {
    for (auto& e : parts_)
        e.durable = e.written;
    checkpoint_ = parts_;
}

void ExtentMap::recoverAfterCrash() {
    parts_ = checkpoint_;
    size_ = parts_.empty() ? 0 : parts_.back().end;
    for (std::size_t i = parts_.size(); i-- > 0;) {
        if (active(parts_[i])) release(i);
    }
}

bool ExtentMap::restoreSealed(std::span<const std::pair<std::uint64_t, std::uint64_t>> sealed) {
    if (size_ == kUnknownSize) return false;
    std::vector<std::pair<std::uint64_t, std::uint64_t>> sorted(sealed.begin(), sealed.end());
    std::sort(sorted.begin(), sorted.end());
    std::vector<Extent> next;
    std::uint64_t cursor = 0;
    for (auto [b, e] : sorted) {
        if (b >= e || e > size_) return false;
        if (b < cursor) {
            if (e <= cursor) continue;
            b = cursor;
        }
        if (b > cursor) next.push_back(vacant(cursor, b));
        Extent s{b, e, e, e, e, 0, 0, Sealed};
        if (!next.empty() && next.back().state == Sealed && next.back().end == b) {
            next.back().end = next.back().submitted = next.back().written = next.back().durable = e;
        } else {
            next.push_back(s);
        }
        cursor = e;
    }
    if (cursor < size_) next.push_back(vacant(cursor, size_));
    if (next.size() > kMaxFragmentsPerJob) return false;
    parts_ = std::move(next);
    checkpoint_ = parts_;
    return validateInvariants();
}

bool ExtentMap::validateInvariants() const {
    if (reservedSize() > kMaxFragmentsPerJob || (size_ == kUnknownSize && parts_.size() != 1))
        return false;
    std::uint64_t cursor = 0;
    std::array<std::uint64_t, kMaxSplitsPerJob> epochs{};
    const Extent* previous = nullptr;
    for (const auto& e : parts_) {
        if (e.begin != cursor || e.begin >= e.end || e.durable < e.begin || e.written < e.durable ||
            e.submitted < e.written || e.end < e.submitted)
            return false;
        if (active(e)) {
            if (!e.ownerJet || e.ownerJet > epochs.size() || epochs[e.ownerJet - 1] || !e.epoch ||
                std::find(epochs.begin(), epochs.end(), e.epoch) != epochs.end())
                return false;
            epochs[e.ownerJet - 1] = e.epoch;
        } else {
            if (e.ownerJet || e.epoch || e.submitted != e.written ||
                (previous && previous->state == e.state))
                return false;
            if (e.state == Free && size_ != kUnknownSize && e.written != e.begin) return false;
            if (e.state == Sealed && e.written != e.end) return false;
        }
        cursor = e.end;
        previous = &e;
    }
    return cursor == size_;
}

} // namespace fractureget
