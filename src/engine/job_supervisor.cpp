// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "job_supervisor.h"
#include "core/pathsafe.h"
#include "core/redacting_log.h"
#include "core/url_utils.h"
#include "extent_map.h"
#include "storage/motw.h"
#include <nuski/core/crypto.h>

#include <algorithm>
#include <condition_variable>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <stdexcept>

namespace fractureget {
namespace fs = std::filesystem;
using namespace std::chrono_literals;
namespace {
using Clock = std::chrono::steady_clock;
using namespace std::chrono;
std::uint64_t millis() {
    return static_cast<std::uint64_t>(
        duration_cast<milliseconds>(Clock::now().time_since_epoch()).count());
}
Error cancelled() { return {ErrorCode::Cancelled, 0, "Cancelled"}; }
Error changed() { return {ErrorCode::RemoteChanged, 0, "Remote representation changed"}; }
Deadline timeout(std::uint32_t seconds) {
    return Deadline::afterMs(static_cast<int>(std::min(seconds, 86400u) * 1000u));
}
std::string utf8(const fs::path& path) {
    auto s = path.u8string();
    return {reinterpret_cast<const char*>(s.data()), s.size()};
}
struct Slot {
    TransferPool& pool;
    SiteManager::Slot id{};
    ~Slot() {
        if (id) pool.release(id);
    }
};
bool sameSize(std::uint64_t a, std::uint64_t b) {
    return a == kUnknownSize || b == kUnknownSize || a == b;
}
} // namespace

std::int64_t serverTime(const std::string& value, bool ftp) {
    std::tm tm{};
    std::istringstream in(value);
    in.imbue(std::locale::classic());
    if (!(in >> std::get_time(&tm, ftp ? "%Y%m%d%H%M%S" : "%a, %d %b %Y %H:%M:%S GMT"))) return 0;
#ifdef _WIN32
    auto when = _mkgmtime(&tm);
#else
    auto when = timegm(&tm);
#endif
    return when > 0 ? static_cast<std::int64_t>(when) : 0;
}

void TransferPool::configure(const AppSettings& s, const std::vector<SiteLimitRule>& rules) {
    std::lock_guard lock(mutex_);
    SiteManager updated(std::max(1u, s.maxGlobalSockets), rules);
    if (sites_.active())
        next_ = std::move(updated);
    else
        sites_ = std::move(updated);
    limiter_.setManualRate(std::clamp<std::uint64_t>(s.manualSpeedLimitKbps, 1, UINT64_MAX / 1024) *
                           1024);
    limiter_.setMode(s.speedLimitMode);
}
void TransferPool::latency(std::uint32_t ms) {
    std::lock_guard lock(mutex_);
    if (ms && (!rtt_ || ms < *rtt_)) rtt_ = ms;
}
std::uint64_t TransferPool::sample(std::uint64_t speed) {
    std::lock_guard lock(mutex_);
    // An RTT-less sample already reflects our own cap. Only accept a new
    // capacity estimate if its 85% budget would actually increase that cap.
    const auto budget = (speed / 100) * 85 + (speed % 100) * 85 / 100;
    if (speed && rtt_)
        limiter_.sample(speed, std::exchange(rtt_, {}));
    else if (!limiter_.rate() || budget > limiter_.rate())
        limiter_.sample(speed);
    return limiter_.rate();
}
std::optional<SiteManager::Slot> TransferPool::acquire(std::string_view host, const JobId& file) {
    std::lock_guard lock(mutex_);
    return sites_.acquire(host, file);
}
void TransferPool::release(SiteManager::Slot slot) {
    std::lock_guard lock(mutex_);
    (void)sites_.release(slot);
    if (next_ && !sites_.active()) {
        sites_ = std::move(*next_);
        next_.reset();
    }
}
bool TransferPool::pace(const JobId& id, std::uint32_t jet, size_t bytes, const CancelToken& token,
                        std::uint32_t priority) {
    std::unique_lock lock(mutex_);
    const auto key = std::pair{id, jet};
    auto& remaining = pending_[key];
    remaining = bytes;
    limiter_.setDemand(id, jet, bytes, priority);
    while (!token.isCancelled()) {
        for (const auto& grant : limiter_.advance(millis()))
            pending_.at({grant.job, grant.jet}) -= grant.bytes;
        if (!remaining) break;
        lock.unlock();
        std::this_thread::sleep_for(5ms);
        lock.lock();
    }
    if (remaining) limiter_.setDemand(id, jet, 0);
    pending_.erase(key);
    return !token.isCancelled();
}

net::Proxy TransferOptions::proxy(const JobRecord& job, bool ftpMode, std::uint32_t index) const {
    std::vector<const net::Proxy*> group;
    for (auto& p : proxies) {
        if (!ftpMode && p.ftp()) continue;
        if (job.multiProxy)
            group.push_back(&p);
        else if (job.proxyId.empty() ? (ftpMode ? p.profile.isFtpDefault : p.profile.isHttpDefault)
                                     : p.profile.id == job.proxyId)
            return p;
    }
    if (!group.empty()) return *group[index % group.size()];
    if (!job.proxyId.empty() || job.multiProxy) throw std::invalid_argument("No compatible proxy");
    return {};
}
net::HttpRequest TransferOptions::http(const JobRecord& job, const std::string& url,
                                       std::uint32_t index) const {
    net::HttpRequest r;
    r.url = url;
    r.proxy = proxy(job, false, index);
    r.userAgent = job.userAgent.empty() ? settings.userAgent : job.userAgent;
    if (job.url == url) {
        r.username = username;
        r.password = password;
        if (settings.sendReferer) r.referer = job.referer;
        if (settings.enableCookies) r.cookie = job.sessionCookies;
    }
    return r;
}
net::FtpRequest TransferOptions::ftp(const JobRecord& job, const std::string& url,
                                     std::uint32_t index) const {
    auto u = downloadUrl(url);
    if (!u || (u->scheme != "ftp" && u->scheme != "ftps"))
        throw std::invalid_argument("Invalid FTP URL");
    net::FtpRequest r;
    r.explicitTls = u->scheme == "ftps";
    r.host = u->host;
    if (r.host.starts_with('[')) r.host = r.host.substr(1, r.host.size() - 2);
    if (u->port) r.port = static_cast<std::uint16_t>(std::stoul(*u->port));
    r.path = nuski::core::Url::percentDecode(u->path.empty() ? "/" : u->path).value();
    r.anonymousEmail = settings.ftpAnonEmail;
    r.proxy = proxy(job, true, index);
    if (job.url == url) {
        r.username = username;
        r.password = password;
    }
    return r;
}
Result<net::HttpResponse> TransferOptions::probe(const JobRecord& job, const std::string& url,
                                                 const CancelToken& token, net::LogFn log,
                                                 bool conditional, seconds* retryAfter) const {
    net::Operation op{&token, timeout(settings.connectTimeoutSec)};
    if (url.starts_with("ftp:") || url.starts_with("ftps:")) {
        auto req = ftp(job, url);
        req.log = std::move(log);
        auto result = net::FtpClient::probe(req, op);
        if (!result) return result.error();
        auto& meta = result.value();
        net::HttpResponse response;
        response.url = url;
        response.status = 200;
        response.lastModified = meta.modified;
        response.size = meta.size;
        response.resume =
            meta.size != kUnknownSize && meta.features.find("REST") != std::string::npos
                ? ResumeSupport::Supported
                : ResumeSupport::Unsupported;
        return response;
    }
    auto req = http(job, url);
    req.log = std::move(log);
    if (conditional) {
        req.ifNoneMatch = job.etag;
        req.ifModifiedSince = job.lastModifiedHeader;
    }
    auto result = conditional ? net::HttpClient::head(req, op) : net::HttpClient::probe(req, op);
    if (!result) return result;
    const auto status = result.value().status;
    if (status == 200 || status == 206 || (conditional && status == 304) ||
        (status == 416 && !result.value().size))
        return result;
    if (retryAfter) *retryAfter = seconds(result.value().retryAfter.value_or(0));
    return Error{ErrorCode::HttpError, status, "HTTP " + std::to_string(status)};
}

// Only the supervisor mutates leases and submits disk tickets. Each network
// producer has one bounded mailbox, so cancellation never needs to drain a body.
struct JobSupervisor::Run {
    struct Jet {
        Slot slot;
        Extent lease;
        CancelToken stop;
        std::string chunk;
        bool pacing{};
        bool done{};
        Error error;
        seconds retryAfter{};
        std::uint64_t offset{}, lastByte{millis()}, started{lastByte};
        std::thread thread;
        explicit Jet(TransferPool& pool) : slot{pool, {}} {}
    };
    JobSupervisor& owner;
    DiskExecutor& disk;
    TransferPool& pool;
    Events events;
    JobRowView row;
    JobRecord& job = row.record;
    TransferOptions options;
    TransferPool individual;
    std::string source;
    seconds retryAfter{};
    ExtentMap map{0};
    DiskExecutor::Handle file;
    std::mutex mutex;
    std::condition_variable wake;
    std::array<std::unique_ptr<Jet>, kMaxSplitsPerJob> jets{};
    std::uint64_t start{millis()}, baseElapsed{}, lastReport{start}, reported{}, lastSync{start},
        synced{};

    Run(JobSupervisor& o, DiskExecutor& d, TransferPool& p, Events e, JobRecord j)
        : owner(o), disk(d), pool(p), events(std::move(e)) {
        job = std::move(j);
        baseElapsed = job.elapsedMs;
    }
    ~Run() { stopAll(); }

    net::LogFn logger(std::int32_t index = -1) {
        return [this, index](LogCategory category, std::string_view msg) {
            auto time = std::chrono::system_clock::now().time_since_epoch();
            events.log({std::chrono::duration_cast<std::chrono::milliseconds>(time).count(), index,
                        category, redactLog(msg)});
        };
    }
    void report(JobStatus status) {
        auto now = millis();
        job.elapsedMs = baseElapsed + now - start;
        job.avgSpeedBps = job.elapsedMs ? job.completedBytes * 1000 / job.elapsedMs : 0;
        if (status != JobStatus::Downloading)
            job.speedBps = 0;
        else if (now > lastReport)
            job.speedBps = (job.completedBytes - std::min(reported, job.completedBytes)) * 1000 /
                           (now - lastReport);
        lastReport = now;
        reported = job.completedBytes;
        job.status = status;
        row.extents.assign(map.extents().begin(), map.extents().end());
        row.activeJets = static_cast<std::uint32_t>(std::count_if(
            jets.begin(), jets.end(), [](auto& j) { return j && !j->stop.isCancelled(); }));
        events.progress(row);
    }
    void checkpoint() {
        SidecarMeta meta;
        meta.totalBytes = job.totalBytes;
        meta.etag = validator();
        meta.lastModified = modifiedValidator();
        for (auto& e : map.extents())
            if (e.written > e.begin) meta.sealed.push_back({e.begin, e.written});
        (void)disk.submit(file, CheckpointSync{std::move(meta)}).get();
        map.markDurable();
        synced = job.completedBytes;
        lastSync = millis();
    }
    // Do not combine partial files from different mirrors, even for equal sizes.
    std::string validator() const {
        if (source == job.url && job.etag.size() <= 320) return job.etag;
        return "source-" + nuski::core::sha256Hex(source + "\n" + job.etag);
    }
    std::string modifiedValidator() const {
        return job.lastModifiedHeader.size() <= 80 ? job.lastModifiedHeader
                                                   : nuski::core::sha256Hex(job.lastModifiedHeader);
    }
    void revoke(ExtentRevoke barrier) {
        for (auto& jet : jets) {
            if (!jet || jet->lease.epoch != barrier.epoch) continue;
            jet->stop.cancel();
            wake.notify_all();
            auto result = disk.submit(file, RevokeBarrier{barrier.epoch, jet->lease.begin}).get();
            if (!map.onRevoked(result.epoch, result.written)) throw std::logic_error("Bad revoke");
            return;
        }
    }
    void stopAll() {
        for (auto& j : jets)
            if (j) j->stop.cancel();
        wake.notify_all();
        for (auto& j : jets) {
            if (j && j->thread.joinable()) j->thread.join();
            j.reset();
        }
    }
    void drain() {
        for (auto& j : jets)
            if (j) j->stop.cancel();
        wake.notify_all();
        for (auto& j : jets)
            if (j)
                if (auto barrier = map.splitMinus(j->lease.epoch)) revoke(*barrier);
        stopAll();
    }
    Error fetch(Jet& j, JobRecord request) {
        const auto index = j.lease.ownerJet - 1;
        auto sink = [&](net::Bytes bytes) -> Error {
            {
                std::lock_guard lock(mutex);
                j.pacing = true;
            }
            if (request.limitKbps &&
                !individual.pace(request.id, j.lease.ownerJet, bytes.size(), j.stop))
                return cancelled();
            if (!pool.pace(request.id, j.lease.ownerJet, bytes.size(), j.stop, request.priority))
                return cancelled();
            std::unique_lock lock(mutex);
            while (!j.chunk.empty() && !j.stop.isCancelled())
                wake.wait_for(lock, 5ms);
            if (j.stop.isCancelled()) return cancelled();
            j.chunk.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
            j.lastByte = millis();
            j.pacing = false;
            wake.notify_all();
            return {};
        };
        net::Operation op{&j.stop, {}};
        const auto begin = j.offset;
        auto log = logger(static_cast<std::int32_t>(index));
        if (source.starts_with("ftp:") || source.starts_with("ftps:")) {
            auto r = options.ftp(request, source, index);
            r.log = log;
            r.begin = begin;
            if (j.lease.end != kUnknownSize) r.end = j.lease.end;
            auto result = net::FtpClient::fetch(r, sink, op);
            if (!result) return result.error();
            if (!sameSize(result.value().size, request.totalBytes) ||
                result.value().modified != request.lastModifiedHeader)
                return changed();
        } else {
            auto r = options.http(request, source, index);
            r.latency = [this](std::uint32_t ms) { pool.latency(ms); };
            r.log = log;
            if (request.resume == ResumeSupport::Supported) {
                r.begin = begin;
                r.end = j.lease.end;
                r.ifRange = request.etag.empty() || request.etag.starts_with("W/")
                                ? request.lastModifiedHeader
                                : request.etag;
            }
            auto result = net::HttpClient::fetch(r, sink, op);
            if (!result) return result.error();
            auto& res = result.value();
            if (res.status != 200 && res.status != 206) {
                j.retryAfter = seconds(res.retryAfter.value_or(0));
                return {ErrorCode::HttpError, res.status, "HTTP " + std::to_string(res.status)};
            }
            if (!sameSize(res.size, request.totalBytes) ||
                (!request.etag.empty() && !res.etag.empty() && res.etag != request.etag) ||
                (!request.lastModifiedHeader.empty() && !res.lastModified.empty() &&
                 res.lastModified != request.lastModifiedHeader))
                return changed();
        }
        return {};
    }

    void fill(const std::string& host, std::uint32_t target) {
        for (std::uint32_t i = 0; i < target; ++i) {
            if (jets[i]) continue;
            auto j = std::make_unique<Jet>(pool);
            j->slot.id = pool.acquire(host, job.url).value_or(0);
            if (!j->slot.id) break;
            auto part = map.lease(i + 1);
            if (!part) part = map.splitPlus(i + 1);
            if (!part) break;
            j->lease = *part;
            jets[i] = std::move(j);
        }
        for (auto& e : map.extents()) {
            if (!e.ownerJet) continue;
            auto& jet = *jets[e.ownerJet - 1];
            if (jet.thread.joinable()) continue;
            jet.lease = e;
            jet.offset = map.rewindForRollback(e.epoch, options.settings.rollbackBytes).value();
            jet.thread = std::thread([this, &jet, request = job]() mutable {
                Error error;
                try {
                    error = fetch(jet, std::move(request));
                } catch (const std::exception& ex) {
                    error = {ErrorCode::ProtocolError, 0, ex.what()};
                }
                std::lock_guard lock(mutex);
                jet.error = std::move(error);
                jet.done = true;
                wake.notify_all();
            });
        }
    }
    Error consume(Jet& jet, std::string_view bytes) {
        auto epoch = jet.lease.epoch;
        auto parts = map.extents();
        auto current = std::ranges::find(parts, epoch, &Extent::epoch);
        if (current == parts.end()) return changed();
        if (jet.offset < jet.lease.begin) {
            auto count = static_cast<size_t>(
                std::min<std::uint64_t>(bytes.size(), jet.lease.begin - jet.offset));
            if (!disk.submit(file, RollbackRead{jet.offset, std::string(bytes.substr(0, count))})
                     .get())
                return {ErrorCode::RemoteChanged, 0, "Rollback verification failed"};
            jet.offset += count;
            bytes.remove_prefix(count);
            if (jet.offset == jet.lease.begin) logger()(LogCategory::State, "Rollback verified");
        }
        if (bytes.empty()) return {};
        const auto end = current->end;
        auto n = std::min<std::uint64_t>(bytes.size(), end - jet.offset);
        if (!map.submit(epoch, jet.offset, jet.offset + n)) return changed();
        auto written =
            disk.submit(file, WriteTicket{epoch, jet.offset,
                                          std::string(bytes.substr(0, static_cast<size_t>(n)))})
                .get();
        if (!map.markWritten(epoch, written)) return changed();
        jet.offset = written;
        job.completedBytes += n;
        // The request on the wire can outlive a split of its unsubmitted tail.
        if (written == end && end != jet.lease.end) {
            jet.stop.cancel();
            wake.notify_all();
        } else if (n != bytes.size())
            return changed();
        return {};
    }
    Error transfer(const std::string& host) {
        const auto& s = options.settings;
        bool first = true;
        auto lastSteal = millis();
        std::optional<std::uint64_t> stolenAt;
        while (true) {
            if (owner.stop_.isCancelled()) return cancelled();
            const auto target = job.resume == ResumeSupport::Supported ? owner.target_.load() : 1u;
            for (size_t i = target; i < jets.size(); ++i)
                if (jets[i])
                    if (auto b = map.splitMinus(jets[i]->lease.epoch)) revoke(*b);
            if (!map.complete()) fill(host, target);
            if (first || millis() - lastReport >= 250) {
                report(JobStatus::Downloading);
                first = false;
            }
            bool busy = false;
            std::uint32_t activeCount = 0;
            bool stalled = false;
            std::array<std::uint64_t, kMaxSplitsPerJob> rates{};
            for (auto& j : jets) {
                if (!j) continue;
                std::unique_lock lock(mutex);
                auto chunk = std::exchange(j->chunk, {});
                auto done = j->done;
                lock.unlock();
                if (!chunk.empty()) {
                    wake.notify_all();
                    busy = true;
                    if (!j->stop.isCancelled())
                        if (auto e = consume(*j, chunk)) return e;
                }
                if (done) {
                    if (!j->stop.isCancelled()) {
                        if (j->error) {
                            retryAfter = j->retryAfter;
                            return j->error;
                        }
                        if (job.totalBytes == kUnknownSize) {
                            if (!map.finishUnknown(j->lease.epoch)) return changed();
                            job.totalBytes = job.completedBytes;
                        } else if (j->offset != j->lease.end)
                            return changed();
                    }
                    j->thread.join();
                    j.reset();
                    busy = true;
                } else if (!j->stop.isCancelled()) {
                    ++activeCount;
                    lock.lock();
                    const auto age =
                        j->pacing || j->done || !j->chunk.empty() ? 0 : millis() - j->lastByte;
                    if (age > std::max(1u, s.dataTimeoutSec) * 1000ULL)
                        return {ErrorCode::TimedOut, 0, "Transfer timed out"};
                    // Zero rate gives stalled jets priority over paced or new jets.
                    if (age > 1500) {
                        stalled = true;
                    } else {
                        auto count = j->offset - std::min(j->offset, j->lease.begin);
                        rates[j->lease.ownerJet - 1] =
                            std::max<std::uint64_t>(1, count * 1000 / (millis() - j->started + 1));
                    }
                }
            }
            if (map.complete() && std::ranges::none_of(jets, [](auto& j) { return bool(j); }))
                return {};
            const bool idle = activeCount < target && !map.complete();
            // Do not reset the timeout indefinitely if the replacement also hangs.
            if (idle && stalled && stolenAt != job.completedBytes && millis() - lastSteal > 1500) {
                if (auto victim = map.steal(rates)) {
                    revoke(*victim);
                    stolenAt = job.completedBytes;
                    lastSteal = millis();
                    logger()(LogCategory::State, "Reassigned stalled range");
                }
            }
            if (job.completedBytes != synced &&
                (millis() - lastSync >= 2000 ||
                 job.completedBytes - synced >= 1024ULL * std::max(1u, s.diskFlushKb)))
                checkpoint();
            if (!busy) {
                std::unique_lock lock(mutex);
                wake.wait_for(lock, 5ms, [&] {
                    return std::ranges::any_of(
                        jets, [](auto& j) { return j && (j->done || !j->chunk.empty()); });
                });
            }
        }
    }
    Result<std::unique_ptr<FileSink>> openStage(const std::string& name) {
        if (job.saveDir.empty() || job.saveDir.find('\0') != job.saveDir.npos)
            return Error{ErrorCode::PathUnsafe, 0, "Invalid save directory"};
        auto dir = fs::path(std::u8string_view(reinterpret_cast<const char8_t*>(job.saveDir.data()),
                                               job.saveDir.size()));
        fs::create_directories(dir);
        bool resume = !job.stagingPath.empty();
        if (!resume && events.automaticName && !job.replaceExisting)
            job.fileName = sanitizeFilename(name.empty() ? job.fileName : name);
        if (!resume && !job.replaceExisting &&
            options.settings.collisionPolicy == FileCollisionPolicy::AutoRename) {
            auto available = availableFilename(dir, job.fileName);
            if (!available) return available.error();
            job.fileName = available.value();
        }
        auto final = safeJoinPath(dir, job.fileName);
        if (!final) return final.error();
        if (!job.replaceExisting && options.settings.collisionPolicy == FileCollisionPolicy::Stop &&
            fs::exists(final.value()))
            return Error{ErrorCode::FileExists, 0, "Destination exists"};
        auto path = final.value();
        path += ".jc!";
        if (job.fileName.size() > 247 ||
            (!resume && (fs::exists(path) || fs::exists(fs::path(path) += ".fgm"))))
            path = final.value().parent_path() / (nuski::core::sha256Hex(job.id) + ".jc!");
        if (resume) {
            auto expected = final.value().parent_path() / (nuski::core::sha256Hex(job.id) + ".jc!");
            if (job.stagingPath == utf8(expected)) path = expected;
            if (job.stagingPath != utf8(path))
                return Error{ErrorCode::PathUnsafe, 0, "Invalid staging path"};
        }
        auto sink = std::make_unique<FileSink>(
            path, resume && fs::exists(path) ? FileSink::Open::Resume : FileSink::Open::Create);
        job.stagingPath = utf8(sink->path());
        return Result<std::unique_ptr<FileSink>>(std::move(sink));
    }
    Error attempt() {
        auto url = downloadUrl(source);
        if (!url) return {ErrorCode::InvalidArgument, 0, "Invalid download URL"};
        Slot slot{pool, {}};
        while (!(slot.id = pool.acquire(url->host, job.url).value_or(0))) {
            if (owner.stop_.isCancelled()) return cancelled();
            std::this_thread::sleep_for(5ms);
        }
        auto probe = options.probe(job, source, owner.stop_, logger(), false, &retryAfter);
        pool.release(std::exchange(slot.id, 0));
        if (!probe) return probe.error();
        const auto& meta = probe.value();
        if (meta.resume == ResumeSupport::Unsupported && !options.settings.downloadNonResumable)
            return {ErrorCode::NotResumable, 0, "Server does not support resuming"};
        if (job.refreshedSource &&
            (source != job.url || meta.resume != ResumeSupport::Supported ||
             meta.size != job.totalBytes || meta.etag.empty() || meta.etag.starts_with("W/") ||
             meta.etag != job.etag || meta.lastModified != job.lastModifiedHeader))
            return {ErrorCode::RemoteChanged, 0, "New link does not match. Partial file preserved"};
        job.resume = meta.resume;
        job.etag = meta.etag;
        job.lastModifiedHeader = meta.lastModified;
        job.serverModEpochSec =
            serverTime(meta.lastModified, url->scheme == "ftp" || url->scheme == "ftps");
        job.totalBytes = meta.size;
        job.verifiedSha256.clear();
        if (owner.stop_.isCancelled()) return cancelled();
        auto opened = openStage(meta.filename);
        if (!opened) return opened.error();
        auto* sink = opened.value().get();
        map = ExtentMap(job.totalBytes, options.settings.minSegmentKb * 1024ULL);
        auto recovered = SidecarMeta::recover(*sink);
        job.completedBytes = 0;
        if (recovered && job.resume == ResumeSupport::Supported &&
            recovered->totalBytes == job.totalBytes && recovered->etag == validator() &&
            recovered->lastModified == modifiedValidator()) {
            std::vector<std::pair<std::uint64_t, std::uint64_t>> ranges;
            for (auto e : recovered->sealed)
                ranges.emplace_back(e.begin, e.end);
            if (map.restoreSealed(ranges))
                for (auto [begin, end] : ranges)
                    job.completedBytes += end - begin;
        }
        if (job.refreshedSource && !job.completedBytes)
            return {ErrorCode::RemoteChanged, 0, "Cannot confirm partial data for the new link"};
        job.refreshedSource = false;
        sink->resize(job.totalBytes == kUnknownSize ? 0 : job.totalBytes,
                     options.settings.preallocateDiskSpace);
        file = disk.attach(std::move(opened.value()));
        reported = job.completedBytes;
        checkpoint();
        Error error;
        try {
            error = transfer(url->host);
        } catch (...) {
            drain();
            throw;
        }
        drain();
        if (error.code == ErrorCode::RemoteChanged || error.code == ErrorCode::NotResumable) {
            map = ExtentMap(job.totalBytes);
            job.completedBytes = 0;
        }
        checkpoint();
        if (error) return error;
        if (owner.stop_.isCancelled()) return cancelled();
        report(JobStatus::Verifying);
        job.verifiedSha256 = disk.sha256(file).get();
        auto expected = job.expectedSha256;
        for (auto& c : expected)
            if (c >= 'A' && c <= 'F') c = static_cast<char>(c + 32);
        if (!expected.empty() && job.verifiedSha256 != expected)
            return {ErrorCode::HashMismatch, 0, "SHA-256 mismatch"};
        if (owner.stop_.isCancelled()) return cancelled();
        report(JobStatus::Finalizing);
        markDownloaded(*sink, job.url);
        if (options.settings.preserveServerTimestamp && job.serverModEpochSec)
            sink->setServerMtime(job.serverModEpochSec);
        events.finalize(job, *sink);
        return {};
    }
    void execute() {
        Error error;
        try {
            options = events.options();
            if (job.limitKbps) {
                AppSettings cap;
                cap.manualSpeedLimitKbps = job.limitKbps;
                cap.speedLimitMode = SpeedLimitMode::Manual;
                individual.configure(cap, {});
            }
            std::vector<std::string> sources{job.url};
            for (auto& mirror : job.mirrors)
                if (mirror.usable) sources.push_back(mirror.url);
            for (auto& url : sources) {
                if (owner.stop_.isCancelled()) {
                    error = cancelled();
                    break;
                }
                source = url;
                retryAfter = 0s;
                error = attempt();
                if (source != job.url && events.mirrorResult && error.code != ErrorCode::Cancelled)
                    events.mirrorResult(source, error);
                file.reset();
                if (!error || job.refreshedSource || error.code == ErrorCode::Cancelled ||
                    error.code == ErrorCode::FileExists || error.code == ErrorCode::PathUnsafe ||
                    error.code == ErrorCode::HashMismatch)
                    break;
                logger()(LogCategory::Error, error.message);
            }
        } catch (const std::exception& ex) {
            error = {ErrorCode::IoError, 0, ex.what()};
        }
        stopAll();
        file.reset();
        row.activeJets = 0;
        job.speedBps = 0;
        row.extents.assign(map.extents().begin(), map.extents().end());
        events.finished(std::move(row), std::move(error), retryAfter);
    }
};

JobSupervisor::JobSupervisor(JobRecord job, DiskExecutor& disk, TransferPool& pool, Events events)
    : target_(std::clamp(job.targetSplits, 1u, 10u)),
      thread_([this, &disk, &pool, j = std::move(job), e = std::move(events)]() mutable {
          Run(*this, disk, pool, std::move(e), std::move(j)).execute();
      }) {}
JobSupervisor::~JobSupervisor() {
    cancel();
    if (thread_.joinable()) thread_.join();
}
void JobSupervisor::cancel() { stop_.cancel(); }
void JobSupervisor::setSplits(std::uint32_t count) { target_ = std::clamp(count, 1u, 10u); }

} // namespace fractureget
