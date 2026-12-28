// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "live_download_engine.h"
#include "core/pathsafe.h"
#include "core/redacting_log.h"
#include "core/url_utils.h"
#include "job_supervisor.h"
#include "net/html_link_parser.h"
#include "scheduler.h"
#include "storage/catalog_store.h"
#include "storage/credential_vault.h"
#include "storage/import_export.h"
#include <nuski/core/crypto.h>
#include <nuski/core/fs.h>

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <set>
#include <thread>

namespace fractureget {
namespace fs = std::filesystem;
using namespace std::chrono_literals;
namespace {
using Clock = std::chrono::steady_clock;
using Json = nuski::core::JsonValue;
using Status = JobStatus;
using Ids = std::vector<JobId>;
template <class Paths> fs::path defaultDir() {
    if constexpr (requires { Paths::appDataDir(); })
        return Paths::appDataDir() / "fractureget";
    else
        return Paths::configDir() / "fractureget";
}
std::string utf8(const fs::path& path) {
    auto s = path.u8string();
    return {reinterpret_cast<const char*>(s.data()), s.size()};
}
fs::path pathOf(const std::string& text) {
    if (text.find('\0') != text.npos) throw std::invalid_argument("Invalid path");
    return fs::path(std::u8string_view(reinterpret_cast<const char8_t*>(text.data()), text.size()));
}
fs::path destination(const JobRecord& job) {
    auto path = safeJoinPath(pathOf(job.saveDir), job.fileName);
    if (!path) throw std::invalid_argument("Invalid destination");
    return path.value();
}
void removePartial(const JobRecord& job) {
    if (job.stagingPath.empty()) return;
    auto stage = pathOf(job.stagingPath);
    const auto final = destination(job);
    if (stage != (fs::path(final) += ".jc!") &&
        stage != final.parent_path() / (nuski::core::sha256Hex(job.id) + ".jc!"))
        throw std::invalid_argument("Invalid staging path");
    auto sidecar = stage;
    sidecar += ".fgm";
    for (const auto& path : {stage, sidecar}) {
        const auto status = fs::symlink_status(path);
        if (fs::exists(status) && !fs::is_regular_file(status))
            throw std::invalid_argument("Invalid partial file");
    }
    // Invalidate resume metadata before removing the data it describes.
    fs::remove(sidecar);
    fs::remove(stage);
}
void removeSidecar(fs::path stage) {
    std::error_code ec;
    fs::remove(stage += ".fgm", ec);
}
std::int64_t timestamp() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}
Error invalid(std::string message) { return {ErrorCode::InvalidArgument, 0, std::move(message)}; }
template <class Fn> auto checked(Fn fn) -> Result<std::invoke_result_t<Fn>> {
    try {
        return fn();
    } catch (const std::invalid_argument& e) {
        return invalid(redactLog(e.what()));
    } catch (const std::exception& e) {
        return Error{ErrorCode::IoError, 0, redactLog(e.what())};
    }
}
std::string normalize(std::string_view url) {
    auto u = downloadUrl(url);
    if (!u) throw std::invalid_argument("Invalid URL");
    u->fragment.reset();
    return u->toString();
}
void append(std::deque<LogEntry>& logs, LogEntry entry) {
    if (logs.size() >= kMaxJobLogLines) logs.pop_front();
    entry.message = redactLog(entry.message);
    logs.push_back(std::move(entry));
}
void sample(std::vector<SpeedSample>& samples, double time, std::uint64_t speed) {
    if (samples.size() >= 1200) samples.erase(samples.begin());
    samples.push_back({time, static_cast<double>(speed) / 1024.});
}

// Task contexts (especially the vault) are constructed and destroyed on the
// worker. Callback delivery owns no engine lock and may re-enter the facade.
template <class Context = std::monostate> class Worker {
    using Task = std::packaged_task<void(Context&)>;
    struct Queue {
        std::mutex mutex;
        std::condition_variable ready;
        std::deque<Task> tasks;
        bool done{};
        void run() {
            Context context;
            for (;;) {
                std::unique_lock lock(mutex);
                ready.wait(lock, [&] { return done || !tasks.empty(); });
                if (tasks.empty()) return;
                auto task = std::move(tasks.front());
                tasks.pop_front();
                lock.unlock();
                task(context);
            }
        }
    };
    std::shared_ptr<Queue> queue = std::make_shared<Queue>();
    std::thread thread{[q = queue] { q->run(); }};

  public:
    template <class Fn> auto post(Fn fn) {
        std::packaged_task<std::invoke_result_t<Fn, Context&>(Context&)> task(std::move(fn));
        auto future = task.get_future();
        {
            std::lock_guard lock(queue->mutex);
            if (!queue->done) queue->tasks.emplace_back(std::move(task));
        }
        queue->ready.notify_one();
        return future;
    }
    void stop(bool discard = false) {
        if (!thread.joinable()) return;
        std::deque<Task> dropped;
        {
            std::lock_guard lock(queue->mutex);
            queue->done = true;
            if (discard) dropped.swap(queue->tasks);
        }
        queue->ready.notify_one();
        if (thread.get_id() == std::this_thread::get_id()) {
            // Last owner released by a callback. The queue lives through run().
            static Worker<> joiner;
            joiner.post([t = std::move(thread)](auto&) mutable { t.join(); });
        } else
            thread.join();
    }
    ~Worker() { stop(); }
};

// Use a single explicit field list in both directions. Unknown fields are
// ignored and absent fields retain their versioned defaults. No session data.
struct Preferences {
    AppSettings settings;
    std::vector<DownloadRule> rules;
    std::vector<ProxyProfile> proxies;
    std::vector<SiteLimitRule> siteLimits;
    std::vector<LoginRule> logins;
    std::vector<SiteFavorite> favorites;
};
struct Details {
    std::string user, requestKey;
    bool automaticName{};
};
#define FIELD(member) visit(#member, value.member)
template <class F> void fields(Details& value, F visit) {
    FIELD(user);
    FIELD(requestKey);
    FIELD(automaticName);
}
template <class F> void fields(Preferences& value, F visit) {
    FIELD(settings);
    FIELD(rules);
    FIELD(proxies);
    FIELD(siteLimits);
    FIELD(logins);
    FIELD(favorites);
}
template <class F> void fields(AppSettings& value, F visit) {
    FIELD(savedSearches);
    FIELD(linkFilters);
    FIELD(startMinimized);
    FIELD(hideWhenMinimized);
    FIELD(minimizeOnClose);
    FIELD(autoStartOnLaunch);
    FIELD(downloadNonResumable);
    FIELD(stopOnError);
    FIELD(useJcTempExtension);
    FIELD(preallocateDiskSpace);
    FIELD(preserveServerTimestamp);
    FIELD(dailyAutoBackup);
    FIELD(writeIndividualLogFile);
    FIELD(moveOrDeleteLogWithFile);
    FIELD(deleteJobOnComplete);
    FIELD(autoSaveMinutes);
    FIELD(minSegmentKb);
    FIELD(diskFlushKb);
    FIELD(defaultSplits);
    FIELD(rememberLastCategory);
    FIELD(lastCategoryId);
    FIELD(defaultSaveDir);
    FIELD(connectTimeoutSec);
    FIELD(dataTimeoutSec);
    FIELD(maxSimultaneousJobs);
    FIELD(maxGlobalSockets);
    FIELD(maxRetries);
    FIELD(retryDelaySec);
    FIELD(alwaysRetry);
    FIELD(stopAfter99EmptyTries);
    FIELD(moveToBottomAfter10Retries);
    FIELD(rollbackBytes);
    FIELD(speedLimitMode);
    FIELD(rememberSpeedMode);
    FIELD(manualSpeedLimitKbps);
    FIELD(userAgent);
    FIELD(sendReferer);
    FIELD(enableCookies);
    FIELD(ftpAnonEmail);
    FIELD(ftpAsciiExtensions);
    FIELD(reuseFtpConnections);
    FIELD(monitorClipboard);
    FIELD(confirmClipboard);
    FIELD(fillCommentFromClipboard);
    FIELD(monitoredExtensions);
    FIELD(browserCaptureEnabled);
    FIELD(confirmBrowserAdd);
    FIELD(graphScaleKbps);
    FIELD(blockMapSizeKb);
    FIELD(showDropZone);
    FIELD(showGraphInDropZone);
    FIELD(compactDesktop);
    FIELD(themeMode);
    FIELD(lightTheme);
    FIELD(darkTheme);
    FIELD(accentColor);
    FIELD(uiDensity);
    FIELD(interfaceStyle);
    FIELD(buttonStyle);
    FIELD(showToolbarText);
    FIELD(showGridLines);
    FIELD(displaySizeInBytes);
    FIELD(categoryMovePolicy);
    FIELD(collisionPolicy);
    FIELD(virusScanEnabled);
    FIELD(virusScannerPath);
    FIELD(virusScannerArgs);
    FIELD(virusScanExtensions);
    FIELD(autoOpenCompleted);
    FIELD(autoOpenExtensions);
    FIELD(exitWhenDone);
    FIELD(shutdownWhenDone);
    FIELD(enableSounds);
    FIELD(showCompletionNotification);
    FIELD(dblClickDownloading);
    FIELD(dblClickFailed);
    FIELD(dblClickCompleted);
    FIELD(schedule);
}
template <class F> void fields(ScheduleConfig& value, F visit) {
    FIELD(enabled);
    FIELD(startHour);
    FIELD(startMinute);
    FIELD(stopEnabled);
    FIELD(stopHour);
    FIELD(stopMinute);
    FIELD(limitKbps);
    FIELD(weekdays);
}
template <class F> void fields(SiteFavorite& value, F visit) {
    FIELD(id);
    FIELD(folder);
    FIELD(name);
    FIELD(url);
    FIELD(username);
    FIELD(credentialRef);
}
template <class F> void fields(LoginRule& value, F visit) {
    FIELD(id);
    FIELD(urlMask);
    FIELD(username);
    FIELD(credentialRef);
}
template <class F> void fields(SiteLimitRule& value, F visit) {
    FIELD(host);
    FIELD(maxConnections);
    FIELD(oneConnectionPerFile);
    FIELD(credentialRef);
}
template <class F> void fields(ProxyProfile& value, F visit) {
    FIELD(id);
    FIELD(title);
    FIELD(host);
    FIELD(port);
    FIELD(type);
    FIELD(noCache);
    FIELD(pasvMode);
    FIELD(authenticate);
    FIELD(username);
    FIELD(credentialRef);
    FIELD(isHttpDefault);
    FIELD(isFtpDefault);
}
template <class F> void fields(DownloadRule& value, F visit) {
    FIELD(id);
    FIELD(name);
    FIELD(enabled);
    FIELD(hostPattern);
    FIELD(extensionPattern);
    FIELD(targetCategoryId);
}
template <class F> void fields(CategoryRecord& value, F visit) {
    FIELD(id);
    FIELD(parentId);
    FIELD(name);
    FIELD(defaultDir);
    FIELD(isSpecial);
    FIELD(sortOrder);
}
template <class F> void fields(MirrorInfo& value, F visit) {
    FIELD(url);
    FIELD(lastPingMs);
    FIELD(probedSize);
    FIELD(usable);
    FIELD(lastError);
}
template <class F> void fields(JobRecord& value, F visit) {
    FIELD(id);
    FIELD(queueOrder);
    FIELD(url);
    FIELD(mirrors);
    FIELD(referer);
    FIELD(userAgent);
    FIELD(categoryId);
    FIELD(saveDir);
    FIELD(fileName);
    FIELD(stagingPath);
    FIELD(comment);
    FIELD(expectedSha256);
    FIELD(verifiedSha256);
    FIELD(collection);
    FIELD(tags);
    FIELD(limitKbps);
    FIELD(priority);
    FIELD(watchUpdates);
    FIELD(replaceExisting);
    FIELD(refreshedSource);
    FIELD(targetSplits);
    FIELD(proxyId);
    FIELD(multiProxy);
    FIELD(credentialRef);
    FIELD(status);
    FIELD(resume);
    FIELD(startMode);
    FIELD(totalBytes);
    FIELD(completedBytes);
    FIELD(elapsedMs);
    FIELD(avgSpeedBps);
    FIELD(retryCount);
    FIELD(emptyRetryCount);
    FIELD(createdEpochSec);
    FIELD(completedEpochSec);
    FIELD(serverModEpochSec);
    FIELD(etag);
    FIELD(lastModifiedHeader);
    FIELD(lastError);
    FIELD(downloadSubdirs);
    FIELD(createLocalSubdirs);
    FIELD(fromBrowser);
}

#undef FIELD
template <class T> Json encode(T& value) {
    if constexpr (std::is_same_v<T, bool> || std::is_same_v<T, std::string>)
        return value;
    else if constexpr (std::is_integral_v<T> || std::is_enum_v<T>)
        return static_cast<std::int64_t>(value);
    else if constexpr (requires { value.begin(); }) {
        Json::Array items;
        for (auto& item : value)
            items.push_back(encode(item));
        return items;
    } else {
        Catalog object;
        fields(value, [&](const char* key, auto& member) { object.emplace(key, encode(member)); });
        return object;
    }
}
template <class T> void decode(const Json& json, T& value) {
    if constexpr (std::is_same_v<T, bool> || std::is_same_v<T, std::string>) {
        if (auto p = json.getIf<T>()) value = *p;
    } else if constexpr (std::is_integral_v<T> || std::is_enum_v<T>) {
        if (auto p = json.getIf<std::int64_t>()) {
            if constexpr (std::is_enum_v<T>) {
                if (std::in_range<std::underlying_type_t<T>>(*p)) value = static_cast<T>(*p);
            } else if (std::in_range<T>(*p) || (std::is_same_v<T, std::uint64_t> && *p == -1))
                value = static_cast<T>(*p);
        }
    } else if constexpr (requires { value.begin(); }) {
        if (auto a = json.getIf<Json::Array>()) {
            if constexpr (requires { value.resize(0); }) value.resize(a->size());
            for (size_t i = 0; i < std::min(a->size(), value.size()); ++i)
                decode((*a)[i], value[i]);
        }
    } else if (auto fieldsMap = json.getIf<Catalog>()) {
        fields(value, [&](const char* key, auto& member) {
            auto it = fieldsMap->find(key);
            if (it != fieldsMap->end()) decode(it->second, member);
        });
    }
}
Json jobJson(JobRecord job, Details details) {
    auto json = encode(job);
    json.getIf<Catalog>()->emplace("details", encode(details));
    return json;
}
void complete(JobRecord& job) {
    job.stagingPath.clear();
    job.replaceExisting = false;
    job.refreshedSource = false;
    job.completedEpochSec = timestamp() / 1000;
    job.status = Status::Completed;
    job.lastError.clear();
    job.speedBps = 0;
}
std::tm localNow() {
    std::tm result{};
    auto now = std::time(nullptr);
#ifdef _WIN32
    localtime_s(&result, &now);
#else
    localtime_r(&now, &result);
#endif
    return result;
}
struct Removal {
    bool permanent, local, partial;
};
struct State {
    Details details;
    std::unique_ptr<JobSupervisor> supervisor;
    std::optional<Removal> removal;
    Status afterPause{Status::Paused};
    Clock::time_point retry{};
    std::uint64_t initial{};
    bool restarting{};
    std::string updateStatus;
    Clock::time_point nextCheck{};
    std::vector<Extent> extents;
    std::uint32_t jets{};
    std::deque<LogEntry> logs;
    std::vector<SpeedSample> history;
};
bool retryable(const Error& error) {
    switch (error.code) {
    case ErrorCode::HttpError:
        return error.osError == 408 || error.osError == 429 ||
               (error.osError >= 500 && error.osError < 600);
    case ErrorCode::TimedOut:
    case ErrorCode::DnsFailed:
    case ErrorCode::ConnectFailed:
    case ErrorCode::ProxyFailed:
    case ErrorCode::ProtocolError:
    case ErrorCode::FtpError:
        return true;
    default:
        return false;
    }
}
} // namespace

struct LiveDownloadEngine::Impl {
    std::deque<std::future<void>> writes;
    fs::path dataDirectory;
    CatalogStore store;
    DiskExecutor disk;
    TransferPool pool;
    Worker<CredentialVault> vault;
    Worker<> auxiliary, delivery, logWriter;
    CancelToken shutdown;
    std::mutex mutex;
    std::condition_variable wake;
    Preferences prefs;
    std::vector<JobRecord> jobs;
    std::map<JobId, State> state;
    std::vector<CategoryRecord> categories;
    std::vector<SpeedSample> history;
    std::mutex snapshotMutex;
    std::shared_ptr<const WorkbenchSnapshot> published;
    SnapshotCallback onSnapshot;
    NoticeCallback onNotice;
    std::uint64_t revision{}, generation{};
    std::vector<std::unique_ptr<JobSupervisor>> retired;
    std::thread ticker;
    std::uint64_t effectiveLimit{};
    bool scheduleOpen{};

    explicit Impl(fs::path dir)
        : dataDirectory(dir.empty() ? defaultDir<nuski::core::StandardPaths>() : dir),
          store(dataDirectory) {
        load();
        ticker = std::thread([this] { loop(); });
    }
    ~Impl() {
        shutdown.cancel();
        {
            std::lock_guard lock(mutex);
            for (auto& [id, s] : state)
                if (s.supervisor) s.supervisor->cancel();
        }
        wake.notify_all();
        ticker.join();
        delivery.stop(true);
        auxiliary.stop(true);
        std::vector<std::unique_ptr<JobSupervisor>> running;
        {
            std::lock_guard lock(mutex);
            for (auto& [id, s] : state)
                if (s.supervisor) running.push_back(std::move(s.supervisor));
        }
        running.clear();
        retired.clear();
        logWriter.stop();
        vault.stop();
        for (auto& w : writes) {
            if (w.valid()) {
                try {
                    w.get();
                } catch (...) {
                }
            }
        }
    }
    JobRecord* find(const JobId& id) {
        auto it = std::ranges::find(jobs, id, &JobRecord::id);
        return it == jobs.end() ? nullptr : &*it;
    }
    CategoryRecord* category(const CategoryId& id) {
        auto it = std::ranges::find(categories, id, &CategoryRecord::id);
        return it == categories.end() ? nullptr : &*it;
    }
    bool descendant(CategoryId id, const CategoryId& parent) {
        for (size_t i = 0; i <= categories.size(); ++i) {
            if (id == parent) return true;
            auto* c = category(id);
            if (!c) return false;
            id = c->parentId;
        }
        return false;
    }
    void notice(EngineNoticeKind kind, const JobId& id, std::string title, std::string body = {}) {
        if (!onNotice || shutdown.isCancelled()) return;
        EngineNotice n{kind, id, std::move(title), redactLog(body)};
        delivery.post([cb = onNotice, n = std::move(n)](auto&) { cb(n); });
    }
    void publish(bool tick = false) {
        auto view = std::make_shared<WorkbenchSnapshot>();
        view->revision = ++revision;
        view->categories = categories;
        auto& settings = prefs.settings;
        view->speedMode = settings.speedLimitMode;
        view->clipboardMonitoring = settings.monitorClipboard;
        view->schedulerActive = scheduleOpen;
        view->exitWhenDone = settings.exitWhenDone;
        view->shutdownWhenDone = settings.shutdownWhenDone;
        auto now = std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
        for (auto& j : jobs) {
            auto& s = state.at(j.id);
            auto& row = view->jobs.emplace_back();
            row.record = j;
            row.record.sessionCookies.clear();
            row.extents = s.extents;
            row.activeJets = s.jets;
            row.updateStatus = s.updateStatus;
            if (j.status == Status::RetryWait)
                row.retryInSec = std::max<std::int64_t>(
                    0, std::chrono::ceil<std::chrono::seconds>(s.retry - Clock::now()).count());
            if (j.status == Status::Completed)
                row.percent = 100.;
            else if (j.totalBytes && j.totalBytes != kUnknownSize) {
                row.percent = 100. * static_cast<double>(j.completedBytes) /
                              static_cast<double>(j.totalBytes);
                if (j.speedBps && j.completedBytes <= j.totalBytes)
                    row.etaSec =
                        static_cast<std::int64_t>((j.totalBytes - j.completedBytes) / j.speedBps);
            }
            if (s.supervisor) {
                ++view->activeJobCount;
                if (tick) sample(s.history, now, j.speedBps);
            }
            if (j.status == Status::Queued) ++view->queuedJobCount;
            view->totalSpeedBps += j.speedBps;
        }
        if (tick) {
            sample(history, now, view->totalSpeedBps);
            effectiveLimit = pool.sample(view->totalSpeedBps);
        }
        view->effectiveLimitBps = effectiveLimit;
        view->globalSpeedHistory = history;
        std::shared_ptr<const WorkbenchSnapshot> next = view;
        {
            std::lock_guard lock(snapshotMutex);
            published.swap(next);
        }
        if (onSnapshot && !shutdown.isCancelled())
            delivery.post([cb = onSnapshot, view](auto&) { cb(view); });
        wake.notify_one();
    }
    void put(Catalog rows) { writes.push_back(store.put(std::move(rows))); }
    void save(const JobRecord& j) { put({{"jobs/" + j.id, jobJson(j, state.at(j.id).details)}}); }
    void saveAll() {
        Catalog rows;
        for (auto& j : jobs)
            rows["jobs/" + j.id] = jobJson(j, state.at(j.id).details);
        if (!rows.empty()) put(std::move(rows));
    }
    void configure() {
        auto settings = prefs.settings;
        scheduleOpen = Scheduler::isOpen(settings.schedule, localNow());
        if (scheduleOpen && settings.schedule.limitKbps) {
            settings.speedLimitMode = SpeedLimitMode::Manual;
            settings.manualSpeedLimitKbps = settings.schedule.limitKbps;
        }
        pool.configure(settings, prefs.siteLimits);
        effectiveLimit = pool.sample(0);
    }
    void savePrefs() {
        configure();
        writes.push_back(store.setDailyBackup(prefs.settings.dailyAutoBackup));
        put({{"settings/app", encode(prefs)}});
        publish();
    }
    void load() {
        auto rows = store.snapshot().get();
        ++generation;
        jobs.clear();
        state.clear();
        categories.clear();
        history.clear();
        prefs = {};
        for (auto& [key, value] : rows) {
            if (key == "settings/app") decode(value, prefs);
            if (key.starts_with("categories/")) {
                auto& c = categories.emplace_back();
                decode(value, c);
                c.id = key.substr(11);
            }
            if (!key.starts_with("jobs/")) continue;
            auto obj = value.getIf<Catalog>();
            if (!obj) throw std::runtime_error("Invalid catalog job");
            if (obj->contains("orphanedFinalize")) {
                store.erase(key).get();
                continue;
            }
            auto& j = jobs.emplace_back();
            decode(value, j);
            j.id = key.substr(5);
            j.targetSplits = std::clamp(j.targetSplits, 1u, 10u);
            auto& details = state[j.id].details;
            if (obj->contains("details")) decode(obj->at("details"), details);
        }
        writes.push_back(store.setDailyBackup(prefs.settings.dailyAutoBackup));
        for (auto& j : jobs) {
            if (j.status == Status::Completed || j.status == Status::Deleted ||
                j.status == Status::Scheduled || j.status == Status::Error ||
                j.status == Status::Paused)
                continue;
            j.status = j.startMode == StartMode::Scheduled ? Status::Scheduled
                       : prefs.settings.autoStartOnLaunch  ? Status::Queued
                                                           : Status::Paused;
        }
        for (auto& intent : store.pendingFinalizations().get()) {
            auto* j = find(intent.jobId);
            if (!j) {
                // Only finishFinalize can erase journal keys. A marked row is
                // also discarded on restart if interrupted between commits.
                store.finishFinalize(intent.jobId, Catalog{{"orphanedFinalize", true}}).get();
                store.erase("jobs/" + intent.jobId).get();
                continue;
            }
            try {
                auto stage = pathOf(intent.stagingPath);
                auto final = destination(*j);
                if (final != pathOf(intent.finalPath) || j->stagingPath != intent.stagingPath ||
                    stage.parent_path() != final.parent_path() || stage.extension() != ".jc!")
                    throw std::runtime_error("Invalid finalization journal");
                const bool pendingRename = fs::exists(stage);
                auto file = std::make_unique<FileSink>(pendingRename ? stage : final,
                                                       FileSink::Open::Resume);
                if (j->totalBytes != kUnknownSize && file->size() != j->totalBytes)
                    throw std::runtime_error("Finalized file length changed");
                j->completedBytes = j->totalBytes = file->size();
                auto* sink = file.get();
                auto handle = disk.attach(std::move(file));
                j->verifiedSha256 =
                    disk.sha256(handle,
                                j->verifiedSha256.empty() ? j->expectedSha256 : j->verifiedSha256)
                        .get();
                if (pendingRename)
                    sink->renameTo(final, j->replaceExisting || prefs.settings.collisionPolicy ==
                                                                    FileCollisionPolicy::Overwrite);
                removeSidecar(stage);
                complete(*j);
            } catch (const std::exception& ex) {
                j->status = Status::Error;
                j->lastError = redactLog(ex.what());
            }
            store.finishFinalize(j->id, jobJson(*j, state.at(j->id).details)).get();
        }
        Catalog defaults;
        for (std::string name :
             {"downloading", "completed", "software", "game", "driver", "mp3", "deleted"}) {
            auto id = "cat/" + name;
            if (category(id)) continue;
            name[0] = static_cast<char>(name[0] - 32);
            categories.push_back(
                {id, {}, name, {}, true, static_cast<std::uint32_t>(categories.size())});
            defaults["categories/" + id] = encode(categories.back());
        }
        if (!defaults.empty()) put(std::move(defaults));
        std::ranges::sort(categories, {}, &CategoryRecord::sortOrder);
        std::ranges::sort(jobs, {}, &JobRecord::queueOrder);
        configure();
        publish();
    }
    TransferOptions resolve(const JobRecord& job, std::string user = {}) {
        TransferOptions result;
        std::string ref = job.credentialRef;
        {
            std::lock_guard lock(mutex);
            result.settings = prefs.settings;
            for (auto& p : prefs.proxies)
                result.proxies.push_back({p, {}});
            if (ref.empty() && user.empty()) {
                if (auto rule = RulesEngine::login(prefs.logins, job.url)) {
                    user = rule->username;
                    ref = rule->credentialRef;
                } else if (auto url = downloadUrl(job.url)) {
                    auto normHost = [](std::string h) {
                        while (!h.empty() && h.back() == '.') h.pop_back();
                        for (auto& ch : h)
                            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                        return h;
                    };
                    const auto target = normHost(url->host);
                    for (auto& site : prefs.siteLimits)
                        if (normHost(site.host) == target) ref = site.credentialRef;
                }
            }
        }
        result.username = std::move(user);
        return vault
            .post([ref, result = std::move(result)](CredentialVault& v) mutable {
                if (!ref.empty()) result.password = v.get(ref).value_or("");
                for (auto& p : result.proxies)
                    if (p.profile.authenticate && !p.profile.credentialRef.empty())
                        p.password = v.get(p.profile.credentialRef).value_or("");
                return std::move(result);
            })
            .get();
    }
    void secret(const std::string& ref, const std::string& password) {
        vault.post([ref, password](CredentialVault& v) { v.put(ref, password); });
    }

    static void mergeProgress(JobRecord& j, JobRecord next) {
        next.targetSplits = j.targetSplits;
        next.queueOrder = j.queueOrder;
        next.categoryId = j.categoryId;
        next.comment = j.comment;
        next.collection = j.collection;
        next.startMode = j.startMode;
        next.mirrors = j.mirrors;
        if (j.status == Status::Pausing && next.status != Status::Completed)
            next.status = Status::Pausing;
        j = std::move(next);
    }
    void launch(JobRecord& j) {
        auto& s = state.at(j.id);
        s.initial = j.completedBytes;
        s.afterPause = Status::Paused;
        j.status = Status::Probing;
        j.lastError.clear();
        save(j);
        const auto id = j.id;
        JobSupervisor::Events events;
        events.automaticName = s.details.automaticName;
        events.options = [this, j, user = s.details.user] { return resolve(j, user); };
        events.log = [this, id](LogEntry entry) {
            std::lock_guard lock(mutex);
            append(state.at(id).logs, std::move(entry));
        };
        events.mirrorResult = [this, id](const std::string& url, const Error& error) {
            std::lock_guard lock(mutex);
            auto& mirrors = find(id)->mirrors;
            for (auto& m : mirrors)
                if (m.url == url) {
                    m.lastError = redactLog(error.message);
                    m.usable = !error || retryable(error);
                }
        };
        events.progress = [this, id](const JobRowView& row) {
            std::lock_guard lock(mutex);
            auto& active = state.at(id);
            auto& record = *find(id);
            auto old = record.status;
            mergeProgress(record, row.record);
            active.extents = row.extents;
            active.jets = row.activeJets;
            if (record.status != old) {
                save(record);
                publish();
            }
        };
        events.finalize = [this, details = s.details,
                           policy = j.replaceExisting ? FileCollisionPolicy::Overwrite
                                                      : prefs.settings.collisionPolicy](
                              JobRecord& record, FileSink& sink) {
            auto path = destination(record);
            if (policy == FileCollisionPolicy::AutoRename && fs::exists(path)) {
                record.fileName = availableFilename(path.parent_path(), record.fileName).value();
                path = destination(record);
            }
            auto stage = sink.path();
            store.put({{"jobs/" + record.id, jobJson(record, details)}}).get();
            store.beginFinalize({record.id, utf8(stage), utf8(path)}).get();
            try {
                sink.renameTo(path, policy == FileCollisionPolicy::Overwrite);
            } catch (const std::exception& ex) {
                // A post-rename directory sync can also throw. Keep that
                // intent for recovery unless the staging file is still here.
                std::error_code ec;
                if (fs::exists(stage, ec)) {
                    record.status = Status::Error;
                    record.lastError = redactLog(ex.what());
                    store.finishFinalize(record.id, jobJson(record, details)).get();
                }
                throw;
            }
            removeSidecar(stage);
            complete(record);
            store.finishFinalize(record.id, jobJson(record, details)).get();
        };
        events.finished = [this](JobRowView row, Error error, std::chrono::seconds retryAfter) {
            std::lock_guard lock(mutex);
            auto& record = *find(row.record.id);
            auto& active = state.at(record.id);
            // Transfer ownership before publishing the terminal state. Even
            // an immediate delete or database reload cannot join us here.
            retired.push_back(std::move(active.supervisor));
            active.jets = 0;
            active.extents = std::move(row.extents);
            mergeProgress(record, std::move(row.record));
            if (!error) {
                notice(EngineNoticeKind::JobCompleted, record.id, "Download complete",
                       record.fileName);
                append(active.logs, {timestamp(), -1, LogCategory::State, "Download complete"});
                if (prefs.settings.deleteJobOnComplete && !active.removal)
                    active.removal = Removal{true, false, false};
            } else if (error.code == ErrorCode::Cancelled || record.status == Status::Pausing) {
                record.status = active.afterPause;
            } else {
                record.lastError = redactLog(error.message);
                append(active.logs, {timestamp(), -1, LogCategory::Error, record.lastError});
                auto& settings = prefs.settings;
                auto delay =
                    retryable(error) && !settings.stopOnError
                        ? Scheduler::retry(jobs, record.id, record.completedBytes > active.initial,
                                           settings)
                        : std::nullopt;
                if (delay) {
                    active.retry = Clock::now() + std::max(*delay, retryAfter);
                    if (record.retryCount % 10 == 0) saveAll();
                } else {
                    record.status = Status::Error;
                    notice(EngineNoticeKind::JobFailed, record.id, "Download failed",
                           record.lastError);
                }
            }
            if (prefs.settings.writeIndividualLogFile &&
                (record.status == Status::Completed || record.status == Status::Error)) {
                auto logs = std::vector<LogEntry>(active.logs.begin(), active.logs.end());
                logWriter.post([this, record, logs = std::move(logs)](auto&) {
                    try {
                        auto folder = dataDirectory / "logs";
                        fs::create_directories(folder);
                        auto path = folder / (nuski::core::sha256Hex(record.id) + ".log");
                        ImportExport::writeJobLog(path, logs);
                    } catch (const std::exception& ex) {
                        std::lock_guard guard(mutex);
                        notice(EngineNoticeKind::Info, record.id, "Log write failed", ex.what());
                    }
                });
            }
            save(record);
            if (!error && std::ranges::all_of(jobs, [](auto& item) {
                    return item.status == Status::Completed || item.status == Status::Deleted;
                })) {
                notice(EngineNoticeKind::AllCompleted, {}, "All downloads complete");
                if (prefs.settings.exitWhenDone)
                    notice(EngineNoticeKind::ExitCountdown, {}, "Exit countdown");
                if (prefs.settings.shutdownWhenDone)
                    notice(EngineNoticeKind::ShutdownCountdown, {}, "Shutdown countdown");
            }
            publish();
        };
        s.supervisor = std::make_unique<JobSupervisor>(j, disk, pool, std::move(events));
    }
    void remove(JobRecord& j, Removal removal) {
        auto id = j.id;
        auto& s = state.at(id);
        if (s.supervisor || s.restarting) {
            s.removal = removal;
            j.status = Status::Pausing;
            if (s.supervisor) s.supervisor->cancel();
            return;
        }
        if (removal.local || removal.partial) {
            auxiliary.post([j, removal](auto&) {
                if (removal.local && j.completedEpochSec) {
                    std::error_code ec;
                    fs::remove(destination(j), ec);
                }
                if (removal.partial) {
                    try {
                        removePartial(j);
                    } catch (...) {
                    }
                }
            });
            if (removal.local) j.completedEpochSec = 0;
            if (removal.partial && !j.stagingPath.empty()) {
                j.stagingPath.clear();
                j.completedBytes = 0;
                s.extents.clear();
            }
        }
        if (removal.permanent) {
            writes.push_back(store.erase("jobs/" + id));
            std::erase_if(jobs, [&](auto& item) { return item.id == id; });
            state.erase(id);
            std::ranges::sort(jobs, {}, &JobRecord::queueOrder);
            for (size_t i = 0; i < jobs.size(); ++i)
                jobs[i].queueOrder = i;
            saveAll();
        } else {
            j.status = Status::Deleted;
            save(j);
        }
    }
    void loop() {
        auto nextTick = Clock::now();
        std::unique_lock lock(mutex);
        while (!shutdown.isCancelled()) {
            const auto now = Clock::now();
            bool tick = now >= nextTick;
            if (tick) nextTick = now + 250ms;
            bool dirty = false;
            while (!writes.empty() && writes.front().wait_for(0ms) == std::future_status::ready) {
                try {
                    writes.front().get();
                } catch (const std::exception& ex) {
                    notice(EngineNoticeKind::Info, {}, "Catalog write failed", ex.what());
                }
                writes.pop_front();
            }
            Ids removed;
            std::size_t count = 0;
            for (auto& [id, s] : state) {
                if (s.removal && !s.supervisor && !s.restarting) removed.push_back(id);
                if (s.supervisor) ++count;
            }
            for (auto& id : removed) {
                auto action = std::exchange(state.at(id).removal, {});
                remove(*find(id), *action);
                dirty = true;
            }
            auto& settings = prefs.settings;
            auto local = localNow();
            if (Scheduler::isOpen(settings.schedule, local) != scheduleOpen) configure();
            std::vector<JobRecord*> queue;
            for (auto& j : jobs) {
                auto& s = state.at(j.id);
                auto before = j.status;
                if (tick && j.status == Status::Completed && j.watchUpdates && !j.url.empty() &&
                    now >= s.nextCheck) {
                    s.nextCheck = now + 24h;
                    inspectLocked({j.id}, false);
                }
                if (j.status == Status::RetryWait && now >= s.retry) j.status = Status::Queued;
                Scheduler::evaluate(settings.schedule, local, std::span(&j, 1));
                if (j.status != before) {
                    if (j.status == Status::Pausing && s.supervisor) {
                        s.afterPause = Status::Scheduled;
                        s.supervisor->cancel();
                    }
                    dirty = true;
                    save(j);
                }
                if (j.status == Status::Queued && !s.supervisor) queue.push_back(&j);
            }
            std::ranges::sort(queue, [](const auto* a, const auto* b) {
                if (a->priority != b->priority) return a->priority > b->priority;
                return a->queueOrder < b->queueOrder;
            });
            for (auto* j : queue) {
                if (count >= std::max(1u, settings.maxSimultaneousJobs)) break;
                try {
                    launch(*j);
                    ++count;
                } catch (const std::exception& e) {
                    j->status = Status::Error;
                    j->lastError = redactLog(e.what());
                    save(*j);
                    notice(EngineNoticeKind::JobFailed, j->id, "Cannot start download",
                           j->lastError);
                }
                dirty = true;
            }
            if (dirty || tick) publish(tick);
            if (!retired.empty()) {
                auto finished = std::exchange(retired, {});
                lock.unlock();
                finished.clear();
                lock.lock();
                continue;
            }
            wake.wait_until(lock, nextTick);
        }
    }
    void change(const Ids& ids, bool all, bool start) {
        std::lock_guard lock(mutex);
        for (auto& j : jobs) {
            if ((!all && std::ranges::find(ids, j.id) == ids.end()) ||
                j.status == Status::Deleted || j.status == Status::Completed ||
                j.status == Status::Finalizing || j.url.empty())
                continue;
            auto& s = state.at(j.id);
            if (!s.supervisor && j.status == Status::Verifying) continue;
            if (start) {
                if (j.status == Status::Verifying) continue;
                if (j.status == Status::Pausing)
                    s.afterPause = Status::Queued;
                else if (!s.supervisor) {
                    j.status = Status::Queued;
                    j.retryCount = j.emptyRetryCount = 0;
                    j.startMode = StartMode::Immediately;
                }
            } else if (s.supervisor || s.restarting) {
                j.status = Status::Pausing;
                s.afterPause = Status::Paused;
                if (s.supervisor) s.supervisor->cancel();
            } else if (j.status != Status::Error)
                j.status = Status::Paused;
            save(j);
        }
        publish();
    }
    void splits(const Ids& ids, bool increase) {
        std::lock_guard lock(mutex);
        for (auto& id : ids)
            if (auto j = find(id)) {
                j->targetSplits = increase ? std::min(j->targetSplits + 1, 10u)
                                           : std::max(1u, j->targetSplits - 1);
                auto& s = state.at(id);
                if (s.supervisor) s.supervisor->setSplits(j->targetSplits);
                save(*j);
            }
        publish();
    }
    void properties(JobRecord& j, const AddJobRequest& r, Details& details) {
        if (r.downloadSubdirs || r.createLocalSubdirs)
            throw std::invalid_argument("Preview the folder in Site Explorer before adding files");
        j.url = normalize(r.url);
        j.mirrors.clear();
        for (auto& url : r.mirrorUrls) {
            MirrorInfo mirror;
            mirror.url = normalize(url);
            j.mirrors.push_back(std::move(mirror));
        }
        j.referer.clear();
        if (auto referer = downloadUrl(r.referer)) {
            referer->fragment.reset();
            j.referer = referer->toString();
        }
        j.userAgent = r.userAgent;
        j.sessionCookies = r.cookies;
        auto u = downloadUrl(j.url).value();
        auto leaf = nuski::core::Url::percentDecode(u.path.substr(u.path.rfind('/') + 1));
        details.automaticName = r.fileName.empty();
        j.fileName = sanitizeFilename(details.automaticName ? leaf.value_or("") : r.fileName);
        j.categoryId =
            r.categoryId.empty()
                ? RulesEngine::category(prefs.rules, u.host, j.fileName).value_or("cat/downloading")
                : r.categoryId;
        if (r.categoryId.empty() && !category(j.categoryId)) j.categoryId = "cat/downloading";
        auto c = category(j.categoryId);
        if (!c) throw std::invalid_argument("Unknown category");
        j.saveDir = r.fromBrowser && !r.destinationConfirmed ? "" : r.saveDir;
        if (j.saveDir.empty())
            j.saveDir = c->defaultDir.empty() ? prefs.settings.defaultSaveDir : c->defaultDir;
        if (j.saveDir.empty())
            j.saveDir = utf8(nuski::core::StandardPaths::homeDir() / "Downloads");
        if (j.saveDir.find('\0') != j.saveDir.npos)
            throw std::invalid_argument("Invalid directory");
        j.comment = r.comment;
        j.collection = r.collection;
        j.tags = r.tags;
        j.priority = std::min(2u, r.priority);
        j.limitKbps = std::min<std::uint64_t>(r.limitKbps, 10000000);
        j.watchUpdates = r.watchUpdates;
        j.expectedSha256 = r.expectedSha256;
        j.targetSplits = std::clamp(r.splits ? r.splits : prefs.settings.defaultSplits, 1u, 10u);
        j.proxyId = r.proxyId;
        j.multiProxy = r.multiProxy;
        j.startMode = r.startMode;
        j.downloadSubdirs = r.downloadSubdirs;
        j.createLocalSubdirs = r.createLocalSubdirs;
        j.fromBrowser = r.fromBrowser;
        if (!r.loginUser.empty() || !r.loginPassword.empty()) {
            details.user = r.loginUser;
            j.credentialRef = "job/" + j.id;
        }
    }
    JobId add(const AddJobRequest& req) {
        Details details;
        if (!req.requestId.empty()) {
            details.requestKey = nuski::core::sha256Hex(req.requestId);
            for (auto& [id, s] : state)
                if (s.details.requestKey == details.requestKey) return id;
        }
        JobRecord j;
        j.id = nuski::core::uuidV4();
        properties(j, req, details);
        if (req.duplicate != DuplicatePolicy::KeepBoth) {
            for (auto& other : jobs) {
                if (j.url != other.url || other.status == Status::Deleted) continue;
                auto& previous = state.at(other.id);
                if (req.duplicate == DuplicatePolicy::Replace) {
                    if (other.status != Status::Completed || previous.supervisor ||
                        previous.restarting || previous.removal)
                        throw std::invalid_argument("Replace requires a completed download");
                    // Only overwrite the original destination, after verification.
                    j.fileName = other.fileName;
                    j.saveDir = other.saveDir;
                    j.id = other.id;
                    j.replaceExisting = true;
                    details.automaticName = false;
                    if (!j.credentialRef.empty()) {
                        j.credentialRef = "job/" + j.id;
                        secret(j.credentialRef, req.loginPassword);
                    }
                    j.createdEpochSec = timestamp() / 1000;
                    j.queueOrder = other.queueOrder;
                    j.status = Status::Queued;
                    j.startMode = StartMode::Immediately;
                    previous = {};
                    previous.details = std::move(details);
                    other = std::move(j);
                    save(other);
                } else if (req.duplicate == DuplicatePolicy::Resume &&
                           (other.status == Status::Paused || other.status == Status::Error ||
                            other.status == Status::RetryWait ||
                            other.status == Status::Scheduled) &&
                           !previous.supervisor && !previous.restarting && !previous.removal) {
                    other.status = Status::Queued;
                    other.startMode = StartMode::Immediately;
                    other.retryCount = other.emptyRetryCount = 0;
                    if (!j.sessionCookies.empty()) other.sessionCookies = j.sessionCookies;
                    save(other);
                }
                return other.id;
            }
        }
        if (!j.credentialRef.empty()) secret(j.credentialRef, req.loginPassword);
        j.status = j.startMode == StartMode::Manual      ? Status::Paused
                   : j.startMode == StartMode::Scheduled ? Status::Scheduled
                                                         : Status::Queued;
        j.createdEpochSec = timestamp() / 1000;
        j.queueOrder = jobs.size();
        state[j.id].details = std::move(details);
        jobs.push_back(j);
        save(j);
        notice(EngineNoticeKind::JobAdded, j.id, "Download added", j.fileName);
        return j.id;
    }
    void resetDownload(JobRecord& job) {
        auto& active = state.at(job.id);
        job.completedBytes = job.elapsedMs = job.avgSpeedBps = 0;
        job.completedEpochSec = 0;
        job.retryCount = job.emptyRetryCount = 0;
        job.refreshedSource = false;
        job.etag.clear();
        job.lastModifiedHeader.clear();
        job.verifiedSha256.clear();
        job.lastError.clear();
        job.stagingPath.clear();
        job.status = active.afterPause;
        active.extents.clear();
        save(job);
    }
    void moveTo(JobRecord& j, const CategoryRecord& c, bool moveFiles);
    void inspectLocked(const Ids&, bool);
};

LiveDownloadEngine::LiveDownloadEngine(fs::path dir)
    : impl_(std::make_unique<Impl>(std::move(dir))) {}
LiveDownloadEngine::~LiveDownloadEngine() = default;
std::shared_ptr<const WorkbenchSnapshot> LiveDownloadEngine::snapshot() const {
    std::lock_guard lock(impl_->snapshotMutex);
    return impl_->published;
}
std::vector<LogEntry> LiveDownloadEngine::jobLogs(const JobId& id) const {
    std::lock_guard lock(impl_->mutex);
    auto it = impl_->state.find(id);
    if (it == impl_->state.end()) return {};
    return {it->second.logs.begin(), it->second.logs.end()};
}
std::vector<SpeedSample> LiveDownloadEngine::jobSpeedHistory(const JobId& id) const {
    std::lock_guard lock(impl_->mutex);
    auto it = impl_->state.find(id);
    return it == impl_->state.end() ? std::vector<SpeedSample>{} : it->second.history;
}
void LiveDownloadEngine::setSnapshotCallback(SnapshotCallback cb) {
    std::lock_guard lock(impl_->mutex);
    impl_->onSnapshot = std::move(cb);
    impl_->publish();
}
void LiveDownloadEngine::setNoticeCallback(NoticeCallback cb) {
    std::lock_guard lock(impl_->mutex);
    impl_->onNotice = std::move(cb);
}
Result<JobId> LiveDownloadEngine::addJob(const AddJobRequest& req) {
    std::lock_guard lock(impl_->mutex);
    auto result = checked([&] { return impl_->add(req); });
    impl_->publish();
    return result;
}
Result<Ids> LiveDownloadEngine::addBatchJobs(const std::vector<AddJobRequest>& requests) {
    std::lock_guard lock(impl_->mutex);
    auto result = checked([&] {
        Ids ids;
        // Validate the entire batch before the first job becomes visible.
        for (const auto& r : requests) {
            if (r.duplicate == DuplicatePolicy::Replace)
                throw std::invalid_argument("Replace one completed download at a time");
            JobRecord trial;
            Details details;
            impl_->properties(trial, r, details);
        }
        for (auto& r : requests)
            ids.push_back(impl_->add(r));
        return ids;
    });
    impl_->publish();
    return result;
}
void LiveDownloadEngine::startJobs(const Ids& ids) { impl_->change(ids, false, true); }
void LiveDownloadEngine::pauseJobs(const Ids& ids) { impl_->change(ids, false, false); }
void LiveDownloadEngine::startAll() { impl_->change({}, true, true); }
void LiveDownloadEngine::pauseAll() { impl_->change({}, true, false); }
void LiveDownloadEngine::increaseSplits(const Ids& ids) { impl_->splits(ids, true); }
void LiveDownloadEngine::decreaseSplits(const Ids& ids) { impl_->splits(ids, false); }

void LiveDownloadEngine::deleteJobs(const Ids& ids, bool permanent, bool local, bool partial) {
    std::lock_guard lock(impl_->mutex);
    for (auto& id : ids)
        if (auto j = impl_->find(id)) impl_->remove(*j, {permanent, local, partial});
    impl_->publish();
}
void LiveDownloadEngine::restoreJobs(const Ids& ids) {
    std::lock_guard lock(impl_->mutex);
    for (auto& id : ids)
        if (auto j = impl_->find(id); j && j->status == Status::Deleted) {
            j->status = j->completedEpochSec ? Status::Completed : Status::Paused;
            impl_->save(*j);
        }
    impl_->publish();
}
void LiveDownloadEngine::moveQueueOrder(const Ids& ids, QueueMoveDir dir) {
    std::lock_guard lock(impl_->mutex);
    auto& jobs = impl_->jobs;
    std::vector<JobRecord*> order;
    for (auto& j : jobs)
        order.push_back(&j);
    std::ranges::sort(order, {}, &JobRecord::queueOrder);
    bool reverse = dir == QueueMoveDir::Down || dir == QueueMoveDir::Bottom;
    if (reverse) std::ranges::reverse(order);
    size_t offset = 0;
    for (size_t i = 0; i < order.size(); ++i) {
        auto& id = order[i]->id;
        if (std::ranges::find(ids, id) == ids.end()) continue;
        auto pos =
            dir == QueueMoveDir::Top || dir == QueueMoveDir::Bottom || i == offset ? offset : i - 1;
        Scheduler::move(jobs, id, reverse ? order.size() - 1 - pos : pos);
        ++offset;
    }
    impl_->saveAll();
    impl_->publish();
}
Result<bool> LiveDownloadEngine::renameJob(const JobId& id, std::string_view name) {
    std::lock_guard lock(impl_->mutex);
    auto j = impl_->find(id);
    if (!j || name.empty() || sanitizeFilename(name) != name || !j->stagingPath.empty() ||
        impl_->state.at(id).supervisor)
        return invalid("Invalid name or busy job");
    return checked([&] {
        JobRecord next = *j;
        next.fileName = name;
        if (j->status == Status::Completed && name != j->fileName)
            FileSink(destination(*j), FileSink::Open::Resume).renameTo(destination(next));
        j->fileName = name;
        impl_->state.at(id).details.automaticName = false;
        impl_->save(*j);
        impl_->publish();
        return true;
    });
}
void LiveDownloadEngine::organizeJobs(const Ids& ids, const std::string& name, bool schedule) {
    std::lock_guard lock(impl_->mutex);
    const std::set<JobId> selected(ids.begin(), ids.end());
    Catalog changed;
    for (auto& record : impl_->jobs) {
        auto* j = &record;
        const auto& id = j->id;
        if (j->status == Status::Deleted || !selected.contains(id)) continue;
        if (!schedule) j->collection = name;
        if (schedule && j->status != Status::Completed && j->status != Status::Verifying &&
            j->status != Status::Finalizing && !j->url.empty()) {
            auto& s = impl_->state.at(id);
            j->startMode = StartMode::Scheduled;
            if (s.supervisor || s.restarting) {
                s.afterPause = Status::Scheduled;
                j->status = Status::Pausing;
                if (s.supervisor) s.supervisor->cancel();
            } else
                j->status = Status::Scheduled;
        }
        changed["jobs/" + id] = jobJson(*j, impl_->state.at(id).details);
    }
    if (!changed.empty()) impl_->put(std::move(changed));
    impl_->publish();
}
Result<bool> LiveDownloadEngine::relocateFile(const JobId& id, const fs::path& path) {
    return checked([&] {
        std::unique_lock lock(impl_->mutex);
        auto* j = impl_->find(id);
        if (!j || !j->completedEpochSec || !j->stagingPath.empty() ||
            (j->status != Status::Completed && j->status != Status::Error))
            throw std::invalid_argument("Select a completed download");
        const auto job = *j;
        const auto gen = impl_->generation;
        lock.unlock();
        const auto name = utf8(path.filename());
        if (sanitizeFilename(name) != name || !fs::is_regular_file(fs::symlink_status(path)))
            throw std::invalid_argument("Choose a regular file");
        const auto dir = utf8(fs::canonical(path.parent_path()));
        auto file = std::make_unique<FileSink>(path, FileSink::Open::Resume);
        if (file->size() != job.totalBytes) throw std::invalid_argument("Different file size");
        auto handle = impl_->disk.attach(std::move(file));
        auto hash = impl_->disk
                        .sha256(handle, job.verifiedSha256.empty() ? job.expectedSha256
                                                                   : job.verifiedSha256)
                        .get();
        lock.lock();
        j = impl_->find(id);
        if (impl_->generation != gen || !j || j->status != job.status ||
            j->verifiedSha256 != job.verifiedSha256 || j->fileName != job.fileName ||
            j->saveDir != job.saveDir)
            throw std::invalid_argument("Download changed while checking the file");
        j->saveDir = dir;
        j->fileName = name;
        j->verifiedSha256 = hash;
        j->status = Status::Completed;
        j->lastError.clear();
        impl_->save(*j);
        impl_->publish();
        return true;
    });
}

void LiveDownloadEngine::updateComment(const JobId& id, std::string text) {
    std::lock_guard lock(impl_->mutex);
    if (auto j = impl_->find(id)) {
        j->comment = std::move(text);
        impl_->save(*j);
        impl_->publish();
    }
}
Result<bool> LiveDownloadEngine::updateJobProperties(const JobId& id, const AddJobRequest& r) {
    std::lock_guard lock(impl_->mutex);
    auto j = impl_->find(id);
    if (!j || impl_->state.at(id).supervisor || impl_->state.at(id).restarting)
        return invalid("Missing or busy job");
    return checked([&] {
        auto next = *j;
        auto details = impl_->state.at(id).details;
        const bool newSource = normalize(r.url) != j->url;
        if (newSource) {
            next.credentialRef.clear();
            details.user.clear();
        }
        impl_->properties(next, r, details);
        if (newSource) {
            next.sessionCookies.clear();
            next.referer.clear();
            next.fromBrowser = false;
            if (j->status == Status::Completed || j->replaceExisting)
                throw std::invalid_argument("Create a new download for a different source");
            if (!j->stagingPath.empty()) {
                if (j->etag.empty() || j->etag.starts_with("W/") || j->totalBytes == kUnknownSize ||
                    j->resume != ResumeSupport::Supported)
                    throw std::invalid_argument(
                        "Cannot confirm identity. Start a separate download");
                next.refreshedSource = true;
            }
        } else if (r.cookies.empty())
            next.sessionCookies = j->sessionCookies;
        if ((!j->stagingPath.empty() || j->status == Status::Completed || j->replaceExisting) &&
            (j->saveDir != next.saveDir || j->fileName != next.fileName))
            throw std::invalid_argument("Cannot change the path of an existing file");
        if ((j->status == Status::Paused || j->status == Status::Scheduled) &&
            j->startMode != r.startMode)
            next.status = r.startMode == StartMode::Scheduled ? Status::Scheduled
                          : r.startMode == StartMode::Manual  ? Status::Paused
                                                              : Status::Queued;
        if (!r.loginUser.empty() || !r.loginPassword.empty())
            impl_->secret(next.credentialRef, r.loginPassword);
        impl_->state.at(id).details = std::move(details);
        *j = std::move(next);
        impl_->save(*j);
        impl_->publish();
        return true;
    });
}
void LiveDownloadEngine::downloadAgain(const Ids& ids) {
    std::lock_guard lock(impl_->mutex);
    for (auto& id : ids) {
        auto j = impl_->find(id);
        if (!j || j->url.empty() || j->status == Status::Deleted || j->status == Status::Verifying)
            continue;
        auto& state = impl_->state.at(id);
        if (state.supervisor || state.restarting || state.removal) continue;
        state.afterPause = Status::Queued;
        if (j->stagingPath.empty()) {
            impl_->resetDownload(*j);
            continue;
        }
        // Keep the validated path reserved until both removals have completed.
        // Pause/delete can change the requested transition while I/O is pending.
        state.restarting = true;
        j->status = Status::Pausing;
        impl_->auxiliary.post([p = impl_.get(), job = *j](auto&) {
            auto result = checked([&] {
                removePartial(job);
                return true;
            });
            std::lock_guard guard(p->mutex);
            auto& active = p->state.at(job.id);
            auto& record = *p->find(job.id);
            active.restarting = false;
            if (result) {
                p->resetDownload(record);
            } else {
                record.status = Status::Error;
                record.lastError = result.error().message;
                append(active.logs, {timestamp(), -1, LogCategory::Error, record.lastError});
                p->notice(EngineNoticeKind::JobFailed, job.id, "Restart failed", record.lastError);
                p->save(record);
            }
            p->publish();
        });
    }
    impl_->publish();
}
void LiveDownloadEngine::addMirror(const JobId& id, std::string url) {
    std::lock_guard lock(impl_->mutex);
    auto u = downloadUrl(url);
    if (auto j = impl_->find(id); j && u) {
        u->fragment.reset();
        MirrorInfo mirror;
        mirror.url = u->toString();
        j->mirrors.push_back(std::move(mirror));
        impl_->save(*j);
        impl_->publish();
    }
}
void LiveDownloadEngine::removeMirror(const JobId& id, size_t index) {
    std::lock_guard lock(impl_->mutex);
    if (auto j = impl_->find(id); j && index < j->mirrors.size()) {
        j->mirrors.erase(j->mirrors.begin() + static_cast<std::ptrdiff_t>(index));
        impl_->save(*j);
        impl_->publish();
    }
}
void LiveDownloadEngine::clearJobLogs(const JobId& id) {
    std::lock_guard lock(impl_->mutex);
    if (impl_->find(id)) impl_->state.at(id).logs.clear();
}
void LiveDownloadEngine::Impl::inspectLocked(const Ids& ids, bool mirrors) {
    for (auto& id : ids)
        if (auto j = find(id)) {
            auxiliary.post([this, job = *j, mirrors, user = state.at(id).details.user,
                            gen = generation](auto&) {
                auto options = checked([&] { return resolve(job, user); });
                for (size_t i = 0; i < (mirrors ? job.mirrors.size() : 1u); ++i) {
                    if (shutdown.isCancelled()) return;
                    auto& url = mirrors ? job.mirrors[i].url : job.url;
                    auto start = Clock::now();
                    auto result = [&]() -> Result<net::HttpResponse> {
                        if (!options) return options.error();
                        try {
                            return options.value().probe(job, url, shutdown, {}, !mirrors);
                        } catch (const std::exception& ex) {
                            return invalid(redactLog(ex.what()));
                        }
                    }();
                    std::lock_guard lock(mutex);
                    auto record = find(job.id);
                    if (!record || gen != generation || job.url != record->url) return;
                    if (mirrors) {
                        if (i >= record->mirrors.size() || record->mirrors[i].url != url) continue;
                        auto& mirror = record->mirrors[i];
                        mirror.lastPingMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                                Clock::now() - start)
                                                .count();
                        mirror.probedSize = result ? result.value().size : kUnknownSize;
                        mirror.usable = result && (job.totalBytes == kUnknownSize ||
                                                   job.totalBytes == mirror.probedSize);
                        mirror.lastError = !result         ? redactLog(result.error().message)
                                           : mirror.usable ? ""
                                                           : "Size mismatch";
                        save(*record);
                        publish();
                    } else {
                        bool changed =
                            result && result.value().status != 304 &&
                            ((!result.value().etag.empty() && result.value().etag != job.etag) ||
                             (!result.value().lastModified.empty() &&
                              result.value().lastModified != job.lastModifiedHeader) ||
                             (result.value().size != kUnknownSize &&
                              result.value().size != job.totalBytes));
                        std::string text = !result   ? result.error().message
                                           : changed ? "Update available"
                                                     : "Unchanged";
                        append(state.at(job.id).logs,
                               {timestamp(), -1, result ? LogCategory::Server : LogCategory::Error,
                                text});
                        state.at(job.id).updateStatus = redactLog(text);
                        publish();
                        notice(EngineNoticeKind::Info, job.id, "Update check", text);
                    }
                }
            });
        }
}
void LiveDownloadEngine::testMirrors(const JobId& id) {
    std::lock_guard guard(impl_->mutex);
    impl_->inspectLocked({id}, true);
}
void LiveDownloadEngine::checkForUpdate(const Ids& ids) {
    std::lock_guard guard(impl_->mutex);
    impl_->inspectLocked(ids, false);
}
void LiveDownloadEngine::verifySha256(const JobId& id) {
    std::lock_guard guard(impl_->mutex);
    auto j = impl_->find(id);
    if (!j || j->status != Status::Completed) return;
    j->status = Status::Verifying;
    impl_->publish();
    impl_->auxiliary.post([p = impl_.get(), job = *j, gen = impl_->generation](auto&) {
        auto hash = checked([&] {
            auto file = p->disk.attach(
                std::make_unique<FileSink>(destination(job), FileSink::Open::Resume));
            return p->disk
                .sha256(file, job.expectedSha256.empty() ? job.verifiedSha256 : job.expectedSha256)
                .get();
        });
        std::lock_guard lock(p->mutex);
        auto target = p->find(job.id);
        if (gen != p->generation || !target || target->status != Status::Verifying) return;
        if (hash) {
            target->verifiedSha256 = hash.value();
            target->status = Status::Completed;
        } else {
            target->status = Status::Error;
            target->lastError = hash.error().message;
            p->notice(EngineNoticeKind::JobFailed, job.id, "Verification failed",
                      target->lastError);
        }
        p->save(*target);
        p->publish();
    });
}
void LiveDownloadEngine::Impl::moveTo(JobRecord& j, const CategoryRecord& c, bool moveFiles) {
    if (moveFiles && !c.defaultDir.empty() && c.defaultDir != j.saveDir &&
        !state.at(j.id).supervisor && j.stagingPath.empty()) {
        if (j.status == Status::Completed) {
            auto result = checked([&] {
                auto next = j;
                next.saveDir = c.defaultDir;
                fs::create_directories(pathOf(next.saveDir));
                FileSink(destination(j), FileSink::Open::Resume).renameTo(destination(next));
                return true;
            });
            if (!result) {
                notice(EngineNoticeKind::Info, j.id, "Move failed", result.error().message);
                return;
            }
        }
        j.saveDir = c.defaultDir;
    }
    j.categoryId = c.id;
    save(j);
}
void LiveDownloadEngine::moveJobsToCategory(const Ids& ids, const CategoryId& category,
                                            bool moveFiles) {
    std::lock_guard lock(impl_->mutex);
    auto c = impl_->category(category);
    if (!c) return;
    for (auto& id : ids)
        if (auto j = impl_->find(id)) impl_->moveTo(*j, *c, moveFiles);
    impl_->publish();
}
Result<CategoryId> LiveDownloadEngine::createCategory(const CategoryId& parent, std::string name,
                                                      std::string dir) {
    std::lock_guard lock(impl_->mutex);
    if (name.empty() || dir.find('\0') != dir.npos || (!parent.empty() && !impl_->category(parent)))
        return invalid("Invalid category");
    CategoryRecord c{"cat/" + nuski::core::uuidV4(),
                     parent,
                     std::move(name),
                     std::move(dir),
                     false,
                     static_cast<std::uint32_t>(impl_->categories.size())};
    impl_->categories.push_back(c);
    impl_->put({{"categories/" + c.id, encode(c)}});
    impl_->publish();
    return c.id;
}
Result<bool> LiveDownloadEngine::updateCategory(const CategoryRecord& c, bool subdirs,
                                                bool moveFiles) {
    std::lock_guard lock(impl_->mutex);
    auto old = impl_->category(c.id);
    if (!old || c.name.empty() || c.defaultDir.find('\0') != c.defaultDir.npos ||
        (!c.parentId.empty() && !impl_->category(c.parentId)) ||
        impl_->descendant(c.parentId, c.id))
        return invalid("Invalid category or parent cycle");
    auto special = old->isSpecial;
    *old = c;
    old->isSpecial = special;
    Catalog rows;
    for (auto& item : impl_->categories) {
        if (item.id != c.id) {
            if (!subdirs || c.defaultDir.empty() || !impl_->descendant(item.id, c.id)) continue;
            auto path = pathOf(c.defaultDir);
            std::vector<std::string> names;
            for (auto node = &item; node && node != old; node = impl_->category(node->parentId))
                names.push_back(sanitizeFilename(node->name));
            for (auto it = names.rbegin(); it != names.rend(); ++it)
                path /= pathOf(*it);
            item.defaultDir = utf8(path);
        }
        rows["categories/" + item.id] = encode(item);
        if (moveFiles)
            for (auto& j : impl_->jobs)
                if (j.categoryId == item.id) impl_->moveTo(j, item, true);
    }
    impl_->put(std::move(rows));
    impl_->publish();
    return true;
}
Result<bool> LiveDownloadEngine::deleteCategory(const CategoryId& id) {
    std::lock_guard lock(impl_->mutex);
    auto c = impl_->category(id);
    if (!c || c->isSpecial) return invalid("Protected or unknown category");
    for (auto& j : impl_->jobs)
        if (j.categoryId == id) {
            j.categoryId = c->parentId.empty() ? "cat/downloading" : c->parentId;
            impl_->save(j);
        }
    for (auto& item : impl_->categories)
        if (item.parentId == id) {
            item.parentId = c->parentId;
            impl_->put({{"categories/" + item.id, encode(item)}});
        }
    std::erase_if(impl_->categories, [&](auto& item) { return item.id == id; });
    impl_->writes.push_back(impl_->store.erase("categories/" + id));
    impl_->publish();
    return true;
}

AppSettings LiveDownloadEngine::settings() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->prefs.settings;
}
void LiveDownloadEngine::updateSettings(const AppSettings& value) {
    std::lock_guard lock(impl_->mutex);
    impl_->prefs.settings = value;
    impl_->savePrefs();
}
std::vector<DownloadRule> LiveDownloadEngine::rules() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->prefs.rules;
}
void LiveDownloadEngine::saveRules(std::vector<DownloadRule> value) {
    std::lock_guard lock(impl_->mutex);
    impl_->prefs.rules = std::move(value);
    impl_->savePrefs();
}
std::vector<ProxyProfile> LiveDownloadEngine::proxies() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->prefs.proxies;
}
void LiveDownloadEngine::saveProxies(std::vector<ProxyProfile> value) {
    std::lock_guard lock(impl_->mutex);
    impl_->prefs.proxies = std::move(value);
    impl_->savePrefs();
}
std::vector<SiteLimitRule> LiveDownloadEngine::siteLimits() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->prefs.siteLimits;
}
void LiveDownloadEngine::saveSiteLimits(std::vector<SiteLimitRule> value) {
    std::lock_guard lock(impl_->mutex);
    impl_->prefs.siteLimits = std::move(value);
    impl_->savePrefs();
}
std::vector<LoginRule> LiveDownloadEngine::logins() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->prefs.logins;
}
void LiveDownloadEngine::saveLogins(std::vector<LoginRule> value) {
    std::lock_guard lock(impl_->mutex);
    impl_->prefs.logins = std::move(value);
    impl_->savePrefs();
}
std::vector<SiteFavorite> LiveDownloadEngine::favorites() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->prefs.favorites;
}
void LiveDownloadEngine::saveFavorites(std::vector<SiteFavorite> value) {
    std::lock_guard lock(impl_->mutex);
    impl_->prefs.favorites = std::move(value);
    impl_->savePrefs();
}

void LiveDownloadEngine::setSpeedMode(SpeedLimitMode mode) {
    std::lock_guard lock(impl_->mutex);
    impl_->prefs.settings.speedLimitMode = mode;
    impl_->savePrefs();
}
void LiveDownloadEngine::setManualSpeedLimitKbps(std::uint64_t rate) {
    std::lock_guard lock(impl_->mutex);
    impl_->prefs.settings.manualSpeedLimitKbps = rate;
    impl_->savePrefs();
}
void LiveDownloadEngine::storeSecret(const std::string& ref, const std::string& secret) {
    impl_->secret(ref, secret);
}

void LiveDownloadEngine::inspectLinks(std::vector<std::string> urls, ProbeCallback cb) {
    if (!cb) return;
    impl_->auxiliary.post([p = impl_.get(), urls = std::move(urls), cb = std::move(cb)](auto&) {
        for (const auto& url : urls) {
            if (p->shutdown.isCancelled()) return;
            LinkMetadata meta;
            meta.url = url;
            try {
                JobRecord j;
                j.url = normalize(url);
                auto opts = p->resolve(j);
                auto result = opts.probe(j, j.url, p->shutdown, {});
                if (result) {
                    meta.size = result.value().size;
                    meta.contentType = result.value().contentType;
                    if (!result.value().filename.empty())
                        meta.filename = sanitizeFilename(result.value().filename);
                } else
                    meta.error = redactLog(result.error().message);
            } catch (const std::exception& e) {
                meta.error = redactLog(e.what());
            }
            if (!cb(std::move(meta))) return;
        }
    });
}

void LiveDownloadEngine::browseSite(std::string url, std::string username, std::string password,
                                    BrowseCallback cb) {
    if (!cb) return;
    impl_->auxiliary.post([p = impl_.get(), url = std::move(url), user = std::move(username),
                           pass = std::move(password), cb = std::move(cb)](auto&) mutable {
        SiteBrowseResult result;
        try {
            JobRecord job;
            result.resolvedUrl = job.url = normalize(url);
            auto opts = p->resolve(job, user);
            if (!user.empty() || !pass.empty()) opts.password = std::move(pass);
            auto log = [&](LogCategory cat, std::string_view text) {
                if (result.logs.size() < kMaxJobLogLines)
                    result.logs.push_back({timestamp(), -1, cat, redactLog(text)});
            };
            net::Operation op{&p->shutdown, Deadline::afterMs(30000)};
            bool ftp = job.url.starts_with("ftp:") || job.url.starts_with("ftps:");
            std::vector<net::RemoteEntry> entries;
            if (ftp) {
                auto r = opts.ftp(job, job.url);
                r.log = log;
                auto listing = net::FtpClient::list(r, op);
                if (listing)
                    entries = std::move(listing.value());
                else
                    result.error = listing.error();
            } else {
                auto r = opts.http(job, job.url);
                r.log = log;
                std::string body;
                auto response = net::HttpClient::fetch(
                    r,
                    [&](net::Bytes bytes) -> Error {
                        if (body.size() + bytes.size() > 16 * 1024 * 1024)
                            return invalid("Directory listing too large");
                        body.append(reinterpret_cast<const char*>(bytes.data()), bytes.size());
                        return {};
                    },
                    op);
                if (!response)
                    result.error = response.error();
                else if (response.value().status != 200)
                    result.error = {ErrorCode::HttpError, response.value().status,
                                    "HTTP listing failed"};
                else {
                    result.resolvedUrl = response.value().url;
                    entries = net::HtmlLinkParser::autoindex(body, result.resolvedUrl);
                }
            }
            for (auto& e : entries) {
                if (ftp) {
                    auto u = downloadUrl(job.url).value();
                    u.path =
                        nuski::core::Url::percentEncode(e.path, "/") + (e.directory ? "/" : "");
                    e.path = u.toString();
                }
                result.entries.push_back(
                    {e.name, e.path, e.directory, e.size, serverTime(e.modified, ftp), {}});
            }
        } catch (const std::exception& e) {
            result.error = invalid(redactLog(e.what()));
        }
        if (!p->shutdown.isCancelled())
            p->delivery.post([cb = std::move(cb), result = std::move(result)](auto&) mutable {
                cb(std::move(result));
            });
    });
}
Result<bool> LiveDownloadEngine::saveDatabaseAs(const fs::path& path) {
    return checked([&] {
        impl_->store.save(path).get();
        return true;
    });
}
Result<bool> LiveDownloadEngine::openDatabase(const fs::path& path) {
    std::lock_guard lock(impl_->mutex);
    for (auto& [id, s] : impl_->state)
        if (s.supervisor || s.restarting) return invalid("Active downloads");
    return checked([&] {
        impl_->store.open(path).get();
        impl_->load();
        return true;
    });
}
Result<size_t> LiveDownloadEngine::mergeDatabase(const fs::path& path) {
    std::lock_guard lock(impl_->mutex);
    for (auto& [id, s] : impl_->state)
        if (s.supervisor || s.restarting) return invalid("Active downloads");
    return checked([&] {
        auto before = impl_->jobs.size();
        impl_->store.merge(path).get();
        impl_->load();
        return impl_->jobs.size() - before;
    });
}
Result<bool> LiveDownloadEngine::exportUrlList(const fs::path& path, const Ids& ids) {
    std::vector<JobRecord> rows;
    auto view = snapshot();
    for (auto& row : view->jobs)
        if (!row.record.url.empty() &&
            (ids.empty() || std::ranges::find(ids, row.record.id) != ids.end()))
            rows.push_back(row.record);
    return checked([&] {
        ImportExport::exportList(path, rows);
        return true;
    });
}
Result<std::vector<std::string>> LiveDownloadEngine::importUrlList(const fs::path& path) {
    return checked([&] { return ImportExport::importList(path); });
}
Result<bool> LiveDownloadEngine::exportHtmlReport(const fs::path& path, const CategoryId& category,
                                                  bool subcats) {
    std::vector<JobRecord> rows;
    {
        std::lock_guard lock(impl_->mutex);
        for (auto& j : impl_->jobs)
            if (category.empty() || j.categoryId == category ||
                (subcats && impl_->descendant(j.categoryId, category)))
                rows.push_back(j);
    }
    return checked([&] {
        ImportExport::exportReport(path, rows);
        return true;
    });
}
Result<bool> LiveDownloadEngine::exportJobLog(const JobId& id, const fs::path& path) {
    return checked([&] {
        ImportExport::writeJobLog(path, jobLogs(id));
        return true;
    });
}
Result<JobId> LiveDownloadEngine::importExistingFile(const fs::path& file,
                                                     const CategoryId& category,
                                                     std::string comment, std::string referer,
                                                     bool move) {
    return checked([&] {
        if (!fs::is_regular_file(fs::symlink_status(file)))
            throw std::invalid_argument("Expected a regular file");
        auto records = ImportExport::importLocal(std::span(&file, 1));
        if (records.empty()) throw std::invalid_argument("Missing file");
        auto& j = records.front();
        std::lock_guard lock(impl_->mutex);
        auto c = impl_->category(category.empty() ? "cat/completed" : category);
        if (!c) throw std::invalid_argument("Invalid category");
        j.categoryId = c->id;
        j.comment = std::move(comment);
        j.referer = referer.empty() ? "" : normalize(referer);
        j.createdEpochSec = j.completedEpochSec = timestamp() / 1000;
        j.queueOrder = impl_->jobs.size();
        if (move && !c->defaultDir.empty() && c->defaultDir != j.saveDir) {
            fs::create_directories(pathOf(c->defaultDir));
            j.saveDir = c->defaultDir;
            FileSink(file, FileSink::Open::Resume).renameTo(destination(j));
        }
        impl_->jobs.push_back(j);
        impl_->state.try_emplace(j.id);
        impl_->save(j);
        impl_->publish();
        return j.id;
    });
}
Result<size_t> LiveDownloadEngine::importExistingFolder(const fs::path& dir,
                                                        const CategoryId& category, bool recursive,
                                                        bool create) {
    return checked([&] {
        if (!fs::is_directory(fs::symlink_status(dir)))
            throw std::invalid_argument("Expected a directory");
        std::vector<fs::path> paths;
        if (recursive)
            paths.push_back(dir);
        else
            for (auto& entry : fs::directory_iterator(dir))
                if (fs::is_regular_file(entry.symlink_status())) paths.push_back(entry.path());
        auto records = ImportExport::importLocal(paths);
        std::lock_guard lock(impl_->mutex);
        auto root = category.empty() ? "cat/completed" : category;
        if (!impl_->category(root)) throw std::invalid_argument("Invalid category");
        std::map<fs::path, CategoryId> folders;
        auto base = fs::canonical(dir);
        Catalog rows;
        for (auto& j : records) {
            j.categoryId = root;
            if (create) {
                auto parent = base;
                for (const auto& component : pathOf(j.saveDir).lexically_relative(base)) {
                    if (component == ".") continue;
                    parent /= component;
                    auto& id = folders[parent];
                    if (id.empty()) {
                        id = "cat/" + nuski::core::uuidV4();
                        CategoryRecord c{id,
                                         j.categoryId,
                                         utf8(component),
                                         utf8(parent),
                                         false,
                                         static_cast<std::uint32_t>(impl_->categories.size())};
                        impl_->categories.push_back(c);
                        rows["categories/" + id] = encode(c);
                    }
                    j.categoryId = id;
                }
            }
            j.createdEpochSec = j.completedEpochSec = timestamp() / 1000;
            j.queueOrder = impl_->jobs.size();
            impl_->jobs.push_back(j);
            impl_->state.try_emplace(j.id);
            rows["jobs/" + j.id] = jobJson(j, {});
        }
        if (!rows.empty()) impl_->put(std::move(rows));
        impl_->publish();
        return records.size();
    });
}
} // namespace fractureget
