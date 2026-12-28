// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "bandwidth_limiter.h"
#include "extent_map.h"
#include "rules_and_site_manager.h"
#include "scheduler.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>

namespace {
using namespace fractureget;
using U64 = std::uint64_t;
constexpr U64 block = kMinSegmentFloorBytes;
unsigned seed;
unsigned step;

#define CHECK(condition)                                                                               \
    do {                                                                                               \
        if (!(condition)) {                                                                            \
            std::fprintf(stderr, "seed %u step %u line %d: %s\n", seed, step, __LINE__, #condition);   \
            std::abort();                                                                              \
        }                                                                                              \
    } while (false)

void extentEdges() {
    ExtentMap empty(0);
    CHECK(empty.complete() && empty.validateInvariants() && !empty.lease(1));
    ExtentMap draining(1);
    const auto last = draining.lease(1);
    CHECK(last && draining.submit(last->epoch, 0, 1) && draining.splitMinus(last->epoch));
    CHECK(draining.markWritten(last->epoch, 1) && !draining.complete());
    CHECK(!draining.lease(2) && draining.onRevoked(last->epoch, 1) && draining.complete());
    draining.recoverAfterCrash();
    const auto replacement = draining.lease(1);
    CHECK(replacement && replacement->epoch != last->epoch && !draining.markWritten(last->epoch, 1));
    ExtentMap zeroStream(kUnknownSize);
    const auto zero = zeroStream.lease(1);
    CHECK(zero && zeroStream.finishUnknown(zero->epoch) && zeroStream.complete());
    ExtentMap map(9 * block + 3, 1);
    CHECK(!map.lease(0) && !map.lease(11));
    const auto first = map.lease(1);
    CHECK(first && !map.lease(1));
    const auto a = first->epoch;
    CHECK(map.submit(a, 0, block + 1));
    const auto second = map.splitPlus(2);
    CHECK(second && second->begin == 5 * block);
    CHECK(!map.submit(a, block + 1, second->begin + 1));
    CHECK(!map.markWritten(a, block + 2));
    CHECK(!map.onRevoked(a, 0));
    CHECK(map.splitMinus(a) && !map.splitMinus(a));
    CHECK(!map.lease(3) && !map.submit(a, block + 1, block + 2));
    CHECK(map.markWritten(a, 21) && !map.onRevoked(a, 20));
    CHECK(map.onRevoked(a, 22) && !map.onRevoked(a, 22));
    const auto next = map.lease(3);
    CHECK(next && next->begin == 22 && !map.markWritten(a, 23));
    CHECK(map.rewindForRollback(next->epoch) == 0);
    CHECK(map.rewindForRollback(next->epoch, 3) == 19);
    std::array<U64, kMaxSplitsPerJob> rates{};
    rates[1] = 1;
    rates[2] = 100;
    const auto barrier = map.steal(rates);
    CHECK(barrier && barrier->epoch == second->epoch && !map.lease(4));
    CHECK(map.onRevoked(barrier->epoch, second->begin));
    CHECK(map.validateInvariants());

    ExtentMap stream(kUnknownSize);
    const auto s = stream.lease(1);
    CHECK(s && !stream.splitPlus(2) && !stream.steal(rates) && !stream.lease(2));
    CHECK(stream.submit(s->epoch, 0, 50) && !stream.finishUnknown(s->epoch));
    CHECK(stream.markWritten(s->epoch, 50) && stream.splitMinus(s->epoch));
    CHECK(stream.onRevoked(s->epoch, 50));
    stream.markDurable();
    const auto resumed = stream.lease(2);
    CHECK(resumed && resumed->submitted == 50 && stream.finishUnknown(resumed->epoch));
    CHECK(stream.complete() && stream.validateInvariants());
    stream.recoverAfterCrash();
    CHECK(!stream.complete() && stream.validateInvariants() && stream.extents()[0].written == 50);
    ExtentMap large(kUnknownSize - 1, block);
    CHECK(large.lease(1) && large.splitPlus(2) && large.validateInvariants());

    // Build many isolated written islands by repeatedly splitting the largest
    // free range and writing only the first byte of its right half.
    ExtentMap fragmented(1024 * block, block);
    for (unsigned i = 0; i < 200; ++i) {
        const auto left = fragmented.lease(1);
        CHECK(left);
        const auto right = fragmented.splitPlus(2);
        if (!right) break;
        CHECK(fragmented.submit(right->epoch, right->begin, right->begin + 1));
        CHECK(fragmented.splitMinus(right->epoch));
        CHECK(fragmented.onRevoked(right->epoch, right->begin + 1));
        CHECK(fragmented.splitMinus(left->epoch));
        CHECK(fragmented.onRevoked(left->epoch, left->begin));
        CHECK(fragmented.validateInvariants());
    }
    CHECK(fragmented.extents().size() >= 253 && fragmented.validateInvariants());
    fragmented.markDurable();
    fragmented.recoverAfterCrash();
    while (!fragmented.complete()) {
        const auto lease = fragmented.lease(1);
        CHECK(lease && fragmented.submit(lease->epoch, lease->begin, lease->end));
        CHECK(fragmented.markWritten(lease->epoch, lease->end) && fragmented.validateInvariants());
    }
}

struct Event {
    U64 due, epoch, begin, end;
    bool barrier;
};

struct Coverage {
    unsigned splits{}, steals{}, disconnects{}, rollbacks{}, crashes{}, reordered{}, writes{};
};

// Distinct epochs may finish out of order. Writes in an epoch remain
// contiguous, and a file FIFO barrier fences all earlier physical writes.
class Simulation {
  public:
    Simulation(unsigned initialSeed, std::span<const unsigned char> reference, Coverage& coverage)
        : random_(initialSeed), source_(reference), disk_(source_.size()), live_(disk_),
          map_(source_.size(), block), coverage_(coverage) {}

    void run() {
        const bool large = source_.size() > block;
        chunk_ = large ? 16384 : 256;
        for (step = 0; !map_.complete() && step < 5000; ++step) {
            now_ += 1 + random_() % 4;
            const auto action = step < (large ? 400u : 25u) ? random_() % 100 : 99;
            if (action < 2) {
                pending_.clear();
                map_.recoverAfterCrash();
                // No overwrites are allowed, so undo exactly the unsynced writes.
                for (const auto& write : dirty_) {
                    std::memset(live_.data() + write.begin, 0, write.end - write.begin);
                    std::memset(disk_.data() + write.begin, 0, write.end - write.begin);
                }
                dirty_.clear();
                ++coverage_.crashes;
            } else if (action < 10) {
                map_.markDurable();
                dirty_.clear();
            } else if (action < 23 && large) {
                addJet(true);
            } else if (action < 30 && large) {
                std::array<U64, kMaxSplitsPerJob> rates{};
                for (auto& rate : rates)
                    rate = 1 + random_() % 1000;
                if (const auto barrier = map_.steal(rates)) {
                    fence(*barrier);
                    ++coverage_.steals;
                }
            } else if (action < 37) {
                if (const auto e = select(false)) {
                    const auto barrier = map_.splitMinus(e->epoch);
                    CHECK(barrier);
                    fence(*barrier);
                    ++coverage_.disconnects;
                }
            } else if (action < 63 && !pending_.empty()) {
                service();
            } else if (!addJet(false)) {
                if (const auto e = select(true); e && pending_.size() < 12)
                    issue(*e);
                else if (!pending_.empty())
                    service();
                else
                    CHECK(false);
            }
            CHECK(map_.validateInvariants());
            for (const auto& event : pending_) {
                const auto e = lookup(event.epoch);
                CHECK(e && event.begin >= e->written && event.end <= e->submitted);
                if (event.barrier) CHECK(e->state == ExtentState::Revoking);
            }
        }
        CHECK(map_.complete() && pending_.empty());
        CHECK(!std::memchr(live_.data(), 0, live_.size()));
        CHECK(std::memcmp(source_.data(), disk_.data(), disk_.size()) == 0);
    }

  private:
    std::minstd_rand random_;
    std::span<const unsigned char> source_;
    std::vector<unsigned char> disk_, live_;
    ExtentMap map_;
    Coverage& coverage_;
    std::vector<Event> pending_, dirty_;
    U64 now_{}, chunk_{};

    std::optional<Extent> lookup(U64 epoch) const {
        for (const auto& e : map_.extents())
            if (e.epoch == epoch) return e;
        return {};
    }

    std::optional<Extent> select(bool needsTail) {
        std::optional<Extent> result;
        unsigned count = 0;
        for (const auto& e : map_.extents()) {
            if (e.state == ExtentState::Leased && (!needsTail || e.submitted < e.end) &&
                random_() % ++count == 0)
                result = e;
        }
        return result;
    }

    bool addJet(bool split) {
        std::array<bool, kMaxSplitsPerJob + 1> used{};
        for (const auto& e : map_.extents())
            used[e.ownerJet] = true;
        for (std::uint32_t jet = 1; jet <= kMaxSplitsPerJob; ++jet) {
            if (used[jet]) continue;
            const auto lease = split ? map_.splitPlus(jet) : map_.lease(jet);
            if (!lease) return false;
            if (split) {
                CHECK(lease->begin % block == 0);
                ++coverage_.splits;
            }
            const auto start = map_.rewindForRollback(lease->epoch);
            CHECK(start && *start <= lease->submitted);
            if (*start < lease->submitted) {
                CHECK(std::memcmp(disk_.data() + *start, source_.data() + *start,
                                  lease->submitted - *start) == 0);
                ++coverage_.rollbacks;
            }
            return true;
        }
        return false;
    }

    void fence(ExtentRevoke barrier) {
        const auto e = lookup(barrier.epoch);
        CHECK(e && e->state == ExtentState::Revoking);
        CHECK(!map_.submit(e->epoch, e->submitted, e->submitted + 1));
        pending_.push_back({now_ + 1, e->epoch, e->submitted, e->submitted, true});
    }

    void issue(const Extent& e) {
        const auto begin = e.submitted;
        const auto end = std::min(e.end, begin + 1 + random_() % chunk_);
        CHECK(end <= source_.size());
        for (const auto& event : pending_)
            CHECK(event.barrier || end <= event.begin || begin >= event.end);
        CHECK(map_.submit(e.epoch, begin, end));
        pending_.push_back({now_ + 1 + random_() % 50, e.epoch, begin, end, false});
    }

    void service() {
        std::size_t index = 0;
        for (std::size_t i = 0; i < pending_.size() && !pending_[i].barrier; ++i) {
            if (pending_[i].due >= pending_[index].due) continue;
            bool blocked = false;
            for (std::size_t j = 0; j < i; ++j)
                if (pending_[j].epoch == pending_[i].epoch) blocked = true;
            if (!blocked) index = i;
        }
        if (index) ++coverage_.reordered;
        const auto event = pending_[index];
        pending_.erase(pending_.begin() + index);
        now_ = std::max(now_, event.due);
        if (event.barrier) {
            CHECK(map_.onRevoked(event.epoch, event.end));
            CHECK(!map_.markWritten(event.epoch, event.end));
        } else {
            const auto length = event.end - event.begin;
            CHECK(!std::memchr(live_.data() + event.begin, 1, length));
            std::memset(live_.data() + event.begin, 1, length);
            std::memcpy(disk_.data() + event.begin, source_.data() + event.begin, length);
            dirty_.push_back(event);
            CHECK(map_.markWritten(event.epoch, event.end));
            ++coverage_.writes;
        }
    }
};

void simulate() {
    Coverage coverage;
    std::vector<unsigned char> source(8 * block + 193);
    std::minstd_rand rng(731);
    for (auto& byte : source)
        byte = static_cast<unsigned char>(rng());
    U64 steps = 0;
    for (seed = 1; seed <= 100000; ++seed) {
        const auto length = seed % 50 == 0 ? source.size() : 1 + rng() % 2048;
        Simulation(seed, std::span(source).first(length), coverage).run();
        steps += step;
    }
    CHECK(steps >= 100000 && coverage.splits && coverage.steals && coverage.disconnects &&
          coverage.rollbacks && coverage.crashes && coverage.reordered && coverage.writes);
    std::printf("100000 seeds, %llu steps, %u writes, %u reordered, %u splits, %u steals, %u crashes\n",
                static_cast<unsigned long long>(steps), coverage.writes, coverage.reordered,
                coverage.splits, coverage.steals, coverage.crashes);
}

U64 total(const std::vector<BandwidthGrant>& grants) {
    U64 sum = 0;
    for (const auto& grant : grants)
        sum += grant.bytes;
    return sum;
}

void bandwidth() {
    BandwidthLimiter unlimited(SpeedLimitMode::Unlimited);
    unlimited.setDemand("a", 1, 789);
    unlimited.setDemand("b", 1, 100);
    unlimited.setDemand("b", 1, 0);
    CHECK(total(unlimited.advance(0)) == 789 && unlimited.advance(0).empty());

    BandwidthLimiter manual(SpeedLimitMode::Manual, 12000);
    manual.setDemand("a", 1, 100000);
    manual.setDemand("a", 2, 100000);
    manual.setDemand("b", 1, 100000);
    CHECK(manual.advance(49).empty());
    U64 a1 = 0, a2 = 0, b = 0;
    for (unsigned tick = 1; tick <= 100; ++tick) {
        const auto grants = manual.advance(50 * tick);
        CHECK(total(grants) == 600 && manual.advance(50 * tick).empty());
        for (const auto& grant : grants) {
            if (grant.job == "b")
                b += grant.bytes;
            else if (grant.jet == 1)
                a1 += grant.bytes;
            else
                a2 += grant.bytes;
        }
    }
    CHECK(a1 == 15000 && a2 == a1 && b == a1 + a2);
    const auto batch = manual.advance(6000);
    CHECK(batch.size() == 3 && total(batch) == 12000);
    CHECK(batch[0].job == "a" && batch[0].jet == 1 && batch[0].bytes == 3000);
    CHECK(batch[1].job == "a" && batch[1].jet == 2 && batch[1].bytes == 3000);
    CHECK(batch[2].job == "b" && batch[2].jet == 1 && batch[2].bytes == 6000);

    BandwidthLimiter weighted(SpeedLimitMode::Manual, 12000);
    weighted.setDemand("low", 1, 20000, 0);
    weighted.setDemand("high", 1, 20000, 2);
    const auto grants = weighted.advance(1000);
    CHECK(total(grants) == 12000);
    CHECK(grants.size() == 2 && grants[0].job == "low" && grants[1].job == "high");
    CHECK(grants[1].bytes == 4 * grants[0].bytes);
    BandwidthLimiter slow(SpeedLimitMode::Manual, 7);
    slow.setDemand("a", 1, 100);
    slow.setDemand("b", 1, 100);
    U64 bytes = 0;
    for (unsigned tick = 1; tick <= 40; ++tick)
        bytes += total(slow.advance(50 * tick));
    CHECK(bytes == 14 && total(slow.advance(20000)) == 7);
    BandwidthLimiter automatic(SpeedLimitMode::Automatic);
    automatic.sample(10000);
    CHECK(automatic.rate() == 8500);
    automatic.setDemand("a", 1, 50000);
    CHECK(total(automatic.advance(1000)) == 8500);
    automatic.sample(10000, 15);
    const auto fast = automatic.rate();
    CHECK(fast > 8500);
    automatic.sample(10000, 130);
    CHECK(automatic.rate() < fast && total(automatic.advance(2000)) == automatic.rate());

    BandwidthLimiter probing(SpeedLimitMode::Automatic);
    probing.sample(0, 10);
    CHECK(probing.rate() == 0);
    probing.setDemand("a", 1, 500);
    CHECK(total(probing.advance(0)) == 500);
    probing.sample(800, 10);
    CHECK(probing.rate() == 840);
    probing.sample(800, 110);
    CHECK(probing.rate() == 420);
    probing.sample(420, 10);
    CHECK(probing.rate() == 441);

    BandwidthLimiter changing(SpeedLimitMode::Manual, 2000);
    CHECK(changing.advance(1000).empty()); // Full bucket at the old rate.
    changing.setDemand("a", 1, 1000);
    changing.setManualRate(400);
    CHECK(changing.advance(1000).empty() && total(changing.advance(1050)) == 20);
    changing.setMode(SpeedLimitMode::Automatic);
    CHECK(changing.rate() == 0);
    changing.sample(200);
    changing.setManualRate(100);
    CHECK(changing.rate() == 170 && total(changing.advance(1150)) == 17);
    changing.setMode(SpeedLimitMode::Manual);
    CHECK(changing.rate() == 100 && total(changing.advance(1200)) == 5);
    changing.setMode(SpeedLimitMode::Unlimited);
    CHECK(total(changing.advance(1200)) == 958);
    changing.setMode(SpeedLimitMode::Manual);
    changing.setDemand("a", 1, 100);
    CHECK(total(changing.advance(1250)) == 5);
}

void rulesAndSites() {
    const DownloadRule rules[] = {{"0", "", false, "*", "*", "disabled"},
                                  {"1", "", true, "*.example.org", "zip; 7z;*.tar.gz", "archives"},
                                  {"2", "", true, "example", ".pdf", "docs"}};
    CHECK(RulesEngine::category(rules, "CDN.Example.ORG.", "a.TAR.GZ?x") == "archives");
    CHECK(RulesEngine::category(rules, "example.org", "a.PDF") == "docs");
    CHECK(!RulesEngine::category(rules, "a.example.org.evil", "a.zip"));
    CHECK(!RulesEngine::category(rules, "a.example.org", "gzip"));
    const DownloadRule any[] = {{"3", "", true, "files", "zip; \t*.* ", "all"},
                                {"4", "", true, "docs", " \t\r\n", "blank"}};
    CHECK(RulesEngine::category(any, "files", "README") == "all");
    CHECK(RulesEngine::category(any, "files", "page.html") == "all");
    CHECK(RulesEngine::category(any, "docs", "README") == "blank");
    const LoginRule logins[] = {{"1", "https://*.example.org/Dl/*", "", ""}};
    CHECK(RulesEngine::login(logins, "https://A.EXAMPLE.ORG/Dl/a"));
    CHECK(!RulesEngine::login(logins, "https://a.example.org/dl/a"));
    CHECK(!RulesEngine::login(logins, "https://a.example.org@other/Dl/a"));
    CHECK(!RulesEngine::login(logins, "https://other/a.example.org/Dl/a"));
    const LoginRule query[] = {{"2", "https://example.org/?file=*", "", ""}};
    CHECK(RulesEngine::login(query, "https://example.org?file=archive"));
    CHECK(!RulesEngine::login(query, "https://example.org?other=archive"));
    const LoginRule root[] = {{"3", "https://example.org/*", "", ""}};
    CHECK(RulesEngine::login(root, "https://example.org?query"));
    CHECK(!RulesEngine::login(root, "https://other?https://example.org/"));

    const SiteLimitRule limits[] = {{"a", 2, true, ""}, {"b", 1, false, ""}};
    SiteManager sites(3, limits);
    const auto a = sites.acquire("A.", "file");
    CHECK(a && !sites.acquire("mirror", "file"));
    const auto b = sites.acquire("b", "two");
    CHECK(b && !sites.acquire("B", "three"));
    const auto c = sites.acquire("a", "three");
    CHECK(c && !sites.acquire("mirror", "four") && sites.active() == 3);
    CHECK(!sites.redirect(*a, "b") && sites.active() == 3);
    CHECK(sites.release(*b) && !sites.release(*b) && !sites.acquire("a", "four"));
    CHECK(sites.redirect(*a, "b") && sites.active() == 2);
    CHECK(sites.acquire("mirror", "file") && !sites.redirect(*a, "a"));
}

void scheduling() {
    ScheduleConfig schedule;
    schedule.enabled = schedule.stopEnabled = true;
    schedule.weekdays.fill(false);
    schedule.weekdays[0] = true;
    std::tm local{};
    local.tm_wday = 1;
    local.tm_hour = 4;
    JobRecord jobs[3];
    jobs[0].id = "c";
    jobs[0].queueOrder = 2;
    jobs[1].id = "a";
    jobs[1].queueOrder = 0;
    jobs[2].id = "b";
    jobs[2].queueOrder = 1;
    jobs[1].status = JobStatus::Scheduled;
    jobs[2].status = JobStatus::Downloading;
    Scheduler::evaluate(schedule, local, jobs);
    CHECK(jobs[1].status == JobStatus::Queued);
    jobs[1].status = JobStatus::Downloading;
    jobs[0].startMode = StartMode::Scheduled;
    const auto checkIgnored = [&](const ScheduleConfig& config, const std::tm& clock) {
        CHECK(!Scheduler::isOpen(config, clock));
        Scheduler::evaluate(config, clock, jobs);
        CHECK(jobs[0].status == JobStatus::Queued && jobs[1].status == JobStatus::Downloading);
    };
    auto invalidClock = local;
    invalidClock.tm_wday = 7;
    checkIgnored(schedule, invalidClock);
    invalidClock = local;
    invalidClock.tm_hour = -1;
    checkIgnored(schedule, invalidClock);
    invalidClock = local;
    invalidClock.tm_min = 60;
    checkIgnored(schedule, invalidClock);
    auto invalidConfig = schedule;
    invalidConfig.startMinute = 60;
    checkIgnored(invalidConfig, local);
    invalidConfig = schedule;
    invalidConfig.stopHour = 24;
    checkIgnored(invalidConfig, local);
    local.tm_hour = 7;
    Scheduler::evaluate(schedule, local, jobs);
    CHECK(jobs[0].status == JobStatus::Scheduled);
    CHECK(jobs[1].status == JobStatus::Pausing && jobs[2].status == JobStatus::Downloading);
    schedule.startHour = 22;
    local.tm_hour = 22;
    CHECK(Scheduler::isOpen(schedule, local));
    local.tm_wday = 2;
    local.tm_hour = 6;
    CHECK(Scheduler::isOpen(schedule, local));
    Scheduler::evaluate(schedule, local, jobs);
    CHECK(jobs[0].status == JobStatus::Queued && jobs[1].status == JobStatus::Pausing);
    jobs[0].status = JobStatus::RetryWait;
    jobs[1].status = JobStatus::Probing;
    local.tm_hour = 7;
    CHECK(!Scheduler::isOpen(schedule, local));
    Scheduler::evaluate(schedule, local, jobs);
    CHECK(jobs[0].status == JobStatus::Scheduled && jobs[1].status == JobStatus::Pausing);
    local.tm_wday = 0;
    local.tm_hour = 23;
    CHECK(!Scheduler::isOpen(schedule, local));
    local.tm_wday = -1;
    CHECK(!Scheduler::isOpen(schedule, local));

    CHECK(Scheduler::move(jobs, "b", 0) && jobs[2].queueOrder == 0 && jobs[0].id == "c");
    AppSettings settings;
    settings.alwaysRetry = true;
    CHECK(Scheduler::retry(jobs, "b", false, settings) == std::chrono::seconds(5));
    CHECK(Scheduler::retry(jobs, "b", true, settings) == std::chrono::seconds(10));
    CHECK(jobs[2].emptyRetryCount == 0);
    for (unsigned i = 1; i <= 98; ++i) {
        CHECK(Scheduler::retry(jobs, "b", false, settings));
        if (i == 8) CHECK(jobs[2].queueOrder == 2 && jobs[2].id == "b");
    }
    CHECK(!Scheduler::retry(jobs, "b", false, settings) && jobs[2].status == JobStatus::Error);
    settings.maxRetries = 0;
    settings.alwaysRetry = false;
    CHECK(!Scheduler::retry(jobs, "a", true, settings));
}
} // namespace

int main() {
    extentEdges();
    bandwidth();
    rulesAndSites();
    scheduling();
    simulate();
}
