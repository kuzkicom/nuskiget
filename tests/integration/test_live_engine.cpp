// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "job_supervisor.h"
#include "live_download_engine.h"
#include "scheduler.h"
#include "storage/catalog_store.h"
#include "storage/sidecar_meta.h"
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <future>
#include <iostream>
#include <nuski/core/crypto.h>
#include <nuski/core/fs.h>
#include <source_location>
#include <thread>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <csignal>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

using namespace fractureget;
using namespace std::chrono_literals;
namespace fs = std::filesystem;
namespace {
#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr)) {                                                                             \
            std::cerr << "Line " << __LINE__ << " failed " << #expr << std::endl;                  \
            std::abort();                                                                          \
        }                                                                                          \
    } while (false)
struct Temp {
    fs::path path = fs::temp_directory_path() / nuski::core::uuidV4();
    Temp() { fs::create_directories(path); }
    ~Temp() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};
std::string utf8(const fs::path& path) {
    auto s = path.u8string();
    return {reinterpret_cast<const char*>(s.data()), s.size()};
}
std::string readFile(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    CHECK(in);
    return {std::istreambuf_iterator<char>(in), {}};
}
template <class F>
void waitFor(F predicate, std::source_location where = std::source_location::current()) {
    const auto start = std::chrono::steady_clock::now();
    bool reported = false;
    while (!predicate()) {
        const auto elapsed = std::chrono::steady_clock::now() - start;
        if (!reported && elapsed >= 3s) {
            std::cerr << "Still waiting in " << where.function_name() << " at line "
                      << where.line() << std::endl;
            reported = true;
        }
        CHECK(elapsed < 8s);
        std::this_thread::sleep_for(5ms);
    }
}
JobRowView row(IDownloadEngine& engine, const JobId& id) {
    auto view = engine.snapshot();
    for (auto& item : view->jobs)
        if (item.record.id == id) return item;
    std::abort();
}
void waitStatus(IDownloadEngine& engine, const JobId& id, JobStatus status,
                std::source_location where = std::source_location::current()) {
    auto last = std::chrono::steady_clock::now();
    waitFor([&] {
        auto r = row(engine, id).record;
        if (r.status == JobStatus::Error && status != r.status) {
            std::cerr << r.lastError << std::endl;
            std::abort();
        }
        if (std::chrono::steady_clock::now() - last >= 3s) {
            std::cerr << "Expected state " << int(status) << ", observed " << int(r.status)
                      << " after " << r.completedBytes << " bytes" << std::endl;
            last = std::chrono::steady_clock::now();
        }
        return r.status == status;
    }, where);
}
void reconcile(bool alreadyRenamed) {
    Temp t;
    auto root = fs::canonical(t.path);
    auto db = root / "catalog";
    auto stage = root / "journal.bin.jc!";
    auto final = root / "journal.bin";
    {
        FileSink file(stage);
        file.write(0, "abc");
        SidecarMeta meta;
        meta.totalBytes = 3;
        meta.sealed.push_back({0, 3});
        meta.checkpoint(file);
        CatalogStore store(db, false);
        Catalog job{
            {"fileName", "journal.bin"},  {"saveDir", utf8(root)},
            {"stagingPath", utf8(stage)}, {"totalBytes", 3},
            {"completedBytes", 3},        {"verifiedSha256", nuski::core::sha256Hex("abc")}};
        store.put({{"jobs/test", job}}).get();
        store.beginFinalize({"test", utf8(stage), utf8(final)}).get();
        store.beginFinalize({"missing", utf8(root / "unused.jc!"), utf8(root / "unused")}).get();
        if (alreadyRenamed) file.renameTo(final);
    }
    {
        LiveDownloadEngine engine(db);
        CHECK(row(engine, "test").record.status == JobStatus::Completed);
        CHECK(readFile(final) == "abc");
        CHECK(!fs::exists(stage) && !fs::exists(root / "journal.bin.jc!.fgm"));
    }
    CatalogStore check(db, false);
    CHECK(check.pendingFinalizations().get().empty());
    CHECK(!check.snapshot().get().contains("jobs/missing"));
}
void automaticRate() {
    TransferPool pool;
    AppSettings settings;
    settings.speedLimitMode = SpeedLimitMode::Automatic;
    pool.configure(settings, {});
    auto rate = pool.sample(1000000);
    CHECK(rate == 850000);
    // Slightly noisy readings of our own paced output are not link estimates.
    for (int tick = 0; tick < 32; ++tick) {
        rate = pool.sample(rate + rate / 100);
        CHECK(rate == 850000);
    }
    CHECK(pool.sample(2000000) == 1700000);
}
void weekdays() {
    ScheduleConfig config;
    config.enabled = config.stopEnabled = true;
    config.weekdays.fill(false);
    config.weekdays[0] = true;
    std::tm local{};
    local.tm_hour = config.startHour;
    JobRecord job;
    job.status = JobStatus::Scheduled;
    Scheduler::evaluate(config, local, std::span(&job, 1));
    CHECK(job.status == JobStatus::Scheduled); // Sunday
    local.tm_wday = 1;
    Scheduler::evaluate(config, local, std::span(&job, 1));
    CHECK(job.status == JobStatus::Queued);
    job.status = JobStatus::Downloading;
    local.tm_hour = config.stopHour;
    Scheduler::evaluate(config, local, std::span(&job, 1));
    CHECK(job.status == JobStatus::Pausing);
}
void browserAndInspection() {
    Temp t;
    LiveDownloadEngine engine(t.path / "db");
    auto parent = engine.createCategory("", "Parent", utf8(t.path)).value();
    auto category = engine.snapshot()->categories.back();
    auto child = engine.createCategory(parent, "Child", "").value();
    category.defaultDir.clear();
    CHECK(engine.updateCategory(category, true, false));
    CHECK(engine.snapshot()->categories.back().defaultDir.empty());
    engine.saveRules({{"old", "Deleted", true, "127.0.0.1", "zip", child}});
    CHECK(engine.deleteCategory(child));
    AddJobRequest request;
    request.startMode = StartMode::Manual;
    request.url = "http://127.0.0.1:1/file.zip";
    request.fromBrowser = true;
    request.proxyId = "missing";
    request.mirrorUrls = {request.url};
    for (auto ref : {"about:blank", "chrome-extension://example/page"}) {
        request.referer = ref;
        auto id = engine.addJob(request).value();
        auto record = row(engine, id).record;
        CHECK(record.referer.empty() && record.categoryId == "cat/downloading");
        engine.testMirrors(id);
        engine.checkForUpdate({id});
        waitFor([&] { return !engine.jobLogs(id).empty(); });
        auto mirror = row(engine, id).record.mirrors.at(0);
        CHECK(!mirror.usable && mirror.lastError == "No compatible proxy");
        CHECK(engine.jobLogs(id).back().category == LogCategory::Error);
    }
}
void partialPaths() {
    Temp t;
    const auto root = fs::canonical(t.path);
    const auto db = root / "db";
    {
        CatalogStore store(db, false);
        for (const std::string id : {"normal", "hashed", "invalid"}) {
            const auto stage =
                root / (id == "hashed" ? nuski::core::sha256Hex(id) + ".jc!" : id + ".bin.jc!");
            FileSink file(stage);
            file.write(0, "partial");
            SidecarMeta meta;
            meta.totalBytes = 100;
            meta.sealed.push_back({0, 7});
            meta.checkpoint(file);
            // A missing proxy stops the replacement before any network I/O.
            Catalog job{{"url", "http://127.0.0.1:1/file"},
                        {"fileName", id == "invalid" ? "different.bin" : id + ".bin"},
                        {"saveDir", utf8(root)},
                        {"proxyId", "missing"},
                        {"stagingPath", utf8(stage)},
                        {"completedBytes", 7},
                        {"status", static_cast<int>(JobStatus::Paused)}};
            store.put({{"jobs/" + id, job}}).get();
        }
    }
    LiveDownloadEngine engine(db);
    engine.downloadAgain({"normal", "normal", "hashed", "invalid"});
    for (const std::string id : {"normal", "hashed", "invalid"}) {
        waitStatus(engine, id, JobStatus::Error);
        auto job = row(engine, id).record;
        if (id == "invalid") {
            CHECK(job.lastError == "Invalid staging path" && !job.stagingPath.empty());
            CHECK(readFile(root / "invalid.bin.jc!") == "partial");
            CHECK(fs::exists(root / "invalid.bin.jc!.fgm"));
        } else {
            CHECK(job.lastError == "No compatible proxy" && job.stagingPath.empty());
            CHECK(job.completedBytes == 0);
            auto name = id == "hashed" ? nuski::core::sha256Hex(id) + ".jc!" : id + ".bin.jc!";
            CHECK(!fs::exists(root / name) && !fs::exists(root / (name + ".fgm")));
        }
    }
}
void offline() {
    partialPaths();
    automaticRate();
    weekdays();
    browserAndInspection();
    reconcile(false);
    reconcile(true);
    Temp t;
    auto db = t.path / "db";
    auto file = t.path / "catalog.fgdb";
    AddJobRequest request;
    request.url = "http://127.0.0.1:1/offline";
    request.startMode = StartMode::Manual;
    request.cookies = "SESSION_MUST_NOT_PERSIST";
    request.requestId = "first";
    request.tags = "reference, docs";
    request.limitKbps = 64;
    request.priority = 2;
    JobId id;
    {
        LiveDownloadEngine engine(db);
        CHECK(engine.snapshot()->categories.size() == 7);
        auto c = engine.createCategory("", "New", utf8(t.path));
        CHECK(c);
        request.categoryId = c.value();
        id = engine.addJob(request).value();
        CHECK(engine.addJob(request).value() == id);
        auto old = engine.snapshot();
        CHECK(old->jobs.size() == 1 && old->jobs.front().record.sessionCookies.empty());
        request.requestId.clear();
        request.url += "2";
        auto other = engine.addJob(request).value();
        engine.organizeJobs({id, other}, "offline", false);
        engine.organizeJobs({id}, "", true);
        CHECK(row(engine, id).record.status == JobStatus::Scheduled);
        CHECK(row(engine, other).record.status == JobStatus::Paused);
        engine.moveQueueOrder({other}, QueueMoveDir::Top);
        CHECK(row(engine, other).record.queueOrder < row(engine, id).record.queueOrder);
        CHECK(old->jobs.size() == 1);
        auto category = engine.snapshot()->categories.back();
        category.name = "Renamed";
        CHECK(engine.updateCategory(category, false, false));
        category.parentId = category.id;
        CHECK(!engine.updateCategory(category, false, false));
        CHECK(engine.deleteCategory(c.value()));
        CHECK(row(engine, id).record.categoryId == "cat/downloading");
        CHECK(!engine.renameJob(id, "../unsafe"));
        CHECK(engine.renameJob(id, "manual.bin"));
        engine.updateComment(id, "<comment>");
        auto prefs = engine.settings();
        prefs.maxSimultaneousJobs = 1;
        prefs.schedule.weekdays[3] = false;
        engine.updateSettings(prefs);
        engine.saveRules({{"rule", "Rule", true, "*", "zip", "cat/software"}});
        engine.saveFavorites({{"site", "", "Local", request.url, "", ""}});
        engine.saveSiteLimits({{"127.0.0.1", 2, true, ""}});
        engine.saveLogins({{"user", "http://127.0.0.1/*", "name", "ref"}});
        ProxyProfile p;
        p.id = "proxy";
        engine.saveProxies({p});
        CHECK(engine.saveDatabaseAs(file));
        CHECK(readFile(file).find(request.cookies) == std::string::npos);
        engine.deleteJobs({other}, true, false, false);
        CHECK(engine.mergeDatabase(file).value() == 1);
        CHECK(engine.mergeDatabase(file).value() == 0);
        CHECK(engine.openDatabase(file));
        CHECK(engine.exportUrlList(t.path / "jobs.lst", {}));
        CHECK(engine.importUrlList(t.path / "jobs.lst").value().size() == 2);
        CHECK(engine.exportHtmlReport(t.path / "report.html", "", true));
        CHECK(readFile(t.path / "report.html").find("&lt;comment&gt;") != std::string::npos);
        CHECK(engine.exportJobLog(id, t.path / "job.log"));
        CHECK(fs::exists(t.path / "job.log"));
        auto dir = t.path / "folder";
        fs::create_directories(dir / "nested");
        std::ofstream(dir / "nested" / "file.txt") << "local";
        CHECK(engine.importExistingFolder(dir, "", false, false).value() == 0);
        CHECK(engine.importExistingFolder(dir, "", true, true).value() == 1);
        auto local =
            engine.importExistingFile(dir / "nested" / "file.txt", "", "", "", false).value();
        engine.verifySha256(local);
        waitStatus(engine, local, JobStatus::Completed);
        CHECK(row(engine, local).record.verifiedSha256 == nuski::core::sha256Hex("local"));
    }
    {
        LiveDownloadEngine engine(db);
        const auto recovered = row(engine, id).record;
        CHECK(recovered.fileName == "manual.bin" && recovered.collection == "offline");
        CHECK(recovered.tags == request.tags && recovered.limitKbps == 64 &&
              recovered.priority == 2);
        CHECK(engine.settings().maxSimultaneousJobs == 1 &&
              !engine.settings().schedule.weekdays[3]);
        CHECK(engine.proxies().size() == 1 && engine.rules().size() == 1 &&
              engine.logins().size() == 1);
        CHECK(engine.favorites().size() == 1 && engine.siteLimits().size() == 1);
    }
}
#ifdef _WIN32
using Socket = SOCKET;
using Length = int;
void dispose(Socket s) { closesocket(s); }
#else
using Socket = int;
using Length = socklen_t;
void dispose(Socket s) { close(s); }
#endif
struct Peer {
    Socket fd;
    explicit Peer(Socket s) : fd(s) { CHECK(fd != static_cast<Socket>(-1)); }
    ~Peer() { dispose(fd); }
    Peer(const Peer&) = delete;
    bool sendText(std::string_view data) {
        while (!data.empty()) {
            auto n = send(fd, data.data(), static_cast<int>(data.size()), 0);
            if (n <= 0) return false;
            data.remove_prefix(static_cast<size_t>(n));
        }
        return true;
    }
    std::string readUntil(std::string_view end) {
        std::string s;
        while (!s.ends_with(end)) {
            char c{};
            if (recv(fd, &c, 1, 0) != 1) return {};
            s += c;
            CHECK(s.size() <= 65536);
        }
        return s;
    }
};
struct Listener {
    Peer listener{socket(AF_INET, SOCK_STREAM, IPPROTO_TCP)};
    std::uint16_t port{};
    Listener() {
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        Length length = static_cast<Length>(sizeof(a));
        auto addr = reinterpret_cast<sockaddr*>(&a);
        CHECK(bind(listener.fd, addr, length) == 0);
        CHECK(getsockname(listener.fd, addr, &length) == 0);
        port = ntohs(a.sin_port);
        CHECK(listen(listener.fd, 32) == 0);
    }
    Socket acceptOne() { return accept(listener.fd, nullptr, nullptr); }
};
struct Server {
    Listener listener;
    std::atomic<bool> stop{};
    std::vector<std::thread> clients;
    std::thread acceptor;
    explicit Server(std::function<void(Peer&)> serve)
        : acceptor([this, serve] {
              while (!stop.load()) {
                  fd_set set;
                  FD_ZERO(&set);
                  FD_SET(listener.listener.fd, &set);
                  timeval tv{0, 20000};
                  if (select(static_cast<int>(listener.listener.fd + 1), &set, nullptr, nullptr,
                             &tv) <= 0)
                      continue;
                  clients.emplace_back([fd = listener.acceptOne(), serve] {
                      Peer peer(fd);
                      serve(peer);
                  });
              }
          }) {}
    ~Server() {
        stop = true;
        acceptor.join();
        for (auto& client : clients)
            client.join();
    }
    std::string url(bool ftp = false) const {
        return std::string(ftp ? "ftp" : "http") + "://127.0.0.1:" + std::to_string(listener.port) +
               "/";
    }
};
struct Http {
    std::string data;
    std::atomic<int> ranges{}, heads{}, failures{}, retries{};
    std::atomic<int> stalledRequests{}, throttled{}, missing{};
    Server server{[this](Peer& p) { handle(p); }};
    Http() : data(4 * 1024 * 1024, '\0') {
        for (size_t i = 0; i < data.size(); ++i)
            data[i] = static_cast<char>((i * 31 + i / 127) % 251);
    }
    void handle(Peer& p) {
        auto request = p.readUntil("\r\n\r\n");
        if (request.empty()) return;
        if (request.starts_with("HEAD ")) {
            CHECK(request.find("If-None-Match: \"etag\"") != request.npos);
            CHECK(request.find("If-Modified-Since: Wed, 21 Oct 2015") != request.npos);
            ++heads;
            p.sendText("HTTP/1.1 304 Not Modified\r\n\r\n");
            return;
        }
        if (request.starts_with("GET / HTTP")) {
            std::string page = "<html><a href=\"file.bin\">file.bin</a></html>";
            p.sendText("HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(page.size()) +
                       "\r\n\r\n" + page);
            return;
        }
        if (request.starts_with("GET /missing")) {
            ++missing;
            p.sendText("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n");
            return;
        }
        if (request.starts_with("GET /throttle") && throttled++ == 0) {
            p.sendText("HTTP/1.1 429 Busy\r\nRetry-After: 1\r\nContent-Length: 0\r\n\r\n");
            return;
        }
        if (request.starts_with("GET /fail") ||
            (request.starts_with("GET /retry") && retries++ == 0)) {
            ++failures;
            p.sendText("HTTP/1.1 500 Error\r\nContent-Length: 0\r\n\r\n");
            return;
        }
        auto pos = request.find("Range: bytes=");
        CHECK(pos != request.npos);
        size_t begin = static_cast<size_t>(std::stoull(request.substr(pos + 13)));
        size_t end =
            static_cast<size_t>(std::stoull(request.substr(request.find('-', pos) + 1))) + 1;
        CHECK(begin < end && end <= data.size());
        if (end > 1) ++ranges;
        const std::string tag = request.starts_with("GET /different") ? "changed" : "etag";
        if (!p.sendText("HTTP/1.1 206 Partial Content\r\nETag: \"" + tag +
                        "\"\r\n"
                        "Last-Modified: Wed, 21 Oct 2015 07:28:00 GMT\r\n"
                        "Content-Disposition: attachment; filename=\"../safe.bin\"\r\n"
                        "Content-Range: bytes " +
                        std::to_string(begin) + "-" + std::to_string(end - 1) + "/" +
                        std::to_string(data.size()) +
                        "\r\nContent-Length: " + std::to_string(end - begin) + "\r\n\r\n"))
            return;
        if (request.starts_with("GET /stall") && end == data.size() / 2 && ++stalledRequests == 1) {
            // The other jet finishes long before this one is judged stalled.
            p.sendText(std::string_view(data).substr(begin, 16384));
            auto until = std::chrono::steady_clock::now() + 5s;
            while (stalledRequests == 1 && std::chrono::steady_clock::now() < until)
                std::this_thread::sleep_for(10ms);
            return;
        }
        for (size_t i = begin; i < end; i += 16384) {
            if (!p.sendText(std::string_view(data).substr(i, std::min<size_t>(16384, end - i))))
                return;
            if (request.starts_with("GET /slow")) std::this_thread::sleep_for(8ms);
        }
    }
};

void httpTests(Http& http) {
    Temp t;
    auto base = http.server.url();
    AddJobRequest r;
    r.url = base + "file";
    r.splits = 4;
    r.expectedSha256 = nuski::core::sha256Hex(http.data);
    r.saveDir = utf8(t.path);
    JobId id;
    {
        std::atomic<bool> completed{}, all{}, exit{}, shutdown{};
        LiveDownloadEngine engine(t.path / "db");
        auto prefs = engine.settings();
        prefs.exitWhenDone = prefs.shutdownWhenDone = true;
        prefs.retryDelaySec = 0;
        engine.updateSettings(prefs);
        engine.setNoticeCallback([&](const EngineNotice& n) {
            if (n.kind == EngineNoticeKind::JobCompleted) completed = true;
            if (n.kind == EngineNoticeKind::AllCompleted) all = true;
            if (n.kind == EngineNoticeKind::ExitCountdown) exit = true;
            if (n.kind == EngineNoticeKind::ShutdownCountdown) shutdown = true;
            CHECK(engine.snapshot());
        });
        id = engine.addJob(r).value();
        waitStatus(engine, id, JobStatus::Completed);
        waitFor([&] { return completed && all && exit && shutdown; });
        auto j = row(engine, id).record;
        CHECK(http.ranges >= 4 && j.fileName == "safe.bin" && j.verifiedSha256 == r.expectedSha256);
        CHECK(readFile(t.path / "safe.bin") == http.data);
        CHECK(!fs::exists(t.path / "safe.bin.jc!") && !fs::exists(t.path / "safe.bin.jc!.fgm"));
        CHECK(j.serverModEpochSec == 1445412480);
        CHECK(engine.exportJobLog(id, t.path / "download.log") &&
              fs::file_size(t.path / "download.log") > 0);
        engine.checkForUpdate({id});
        waitFor([&] { return http.heads > 0; });
        engine.verifySha256(id);
        waitStatus(engine, id, JobStatus::Completed);
    }
    {
        LiveDownloadEngine engine(t.path / "db");
        CHECK(row(engine, id).record.verifiedSha256 == r.expectedSha256);
        r.fileName = "bad.bin";
        auto good = std::exchange(r.expectedSha256, std::string(64, '0'));
        auto bad = engine.addJob(r).value();
        waitStatus(engine, bad, JobStatus::Error);
        CHECK(row(engine, bad).record.lastError.find("SHA-256") != std::string::npos);
        CHECK(!fs::exists(t.path / "bad.bin"));
        r.expectedSha256 = good;
        r.fileName = "mirror.bin";
        r.url = base + "fail";
        r.mirrorUrls = {base + "file"};
        r.startMode = StartMode::Manual;
        auto mirror = engine.addJob(r).value();
        engine.testMirrors(mirror);
        waitFor([&] { return row(engine, mirror).record.mirrors.at(0).lastPingMs >= 0; });
        CHECK(row(engine, mirror).record.mirrors.at(0).usable);
        engine.startJobs({mirror});
        waitStatus(engine, mirror, JobStatus::Completed);
        CHECK(http.failures > 0 && readFile(t.path / "mirror.bin") == http.data);
        r.startMode = StartMode::Immediately;
        r.fileName = "retry.bin";
        r.url = base + "retry";
        r.mirrorUrls.clear();
        auto retry = engine.addJob(r).value();
        waitStatus(engine, retry, JobStatus::Completed);
        CHECK(row(engine, retry).record.retryCount == 1);
        r.url = base + "missing";
        auto missing = engine.addJob(r).value();
        waitStatus(engine, missing, JobStatus::Error);
        CHECK(http.missing == 1 && row(engine, missing).record.retryCount == 0);
        r.url = base + "throttle";
        auto start = std::chrono::steady_clock::now();
        auto throttle = engine.addJob(r).value();
        waitStatus(engine, throttle, JobStatus::RetryWait);
        waitStatus(engine, throttle, JobStatus::Completed);
        CHECK(std::chrono::steady_clock::now() - start >= 1s);
    }
}
void resumeTests(Http& http) {
    Temp t;
    auto db = t.path / "db";
    AddJobRequest req;
    req.url = http.server.url() + "slow";
    req.fileName = "resume.bin";
    req.splits = 1;
    req.saveDir = utf8(t.path);
    req.expectedSha256 = nuski::core::sha256Hex(http.data);
    JobId id;
    {
        LiveDownloadEngine engine(db);
        auto prefs = engine.settings();
        prefs.maxSimultaneousJobs = 1;
        prefs.speedLimitMode = SpeedLimitMode::Manual;
        prefs.manualSpeedLimitKbps = 1024;
        engine.updateSettings(prefs);
        id = engine.addJob(req).value();
        waitFor([&] { return row(engine, id).record.completedBytes > 0; });
        engine.increaseSplits({id});
        waitFor([&] { return row(engine, id).activeJets == 2; });
        engine.decreaseSplits({id});
        waitFor([&] { return row(engine, id).activeJets == 1; });
        CHECK(row(engine, id).record.targetSplits == 1);
        req.fileName = "queued.bin";
        auto other = engine.addJob(req).value();
        CHECK(row(engine, other).record.status == JobStatus::Queued);
        engine.pauseJobs({other});
        auto start = std::chrono::steady_clock::now();
        engine.pauseJobs({id});
        waitStatus(engine, id, JobStatus::Paused);
        CHECK(std::chrono::steady_clock::now() - start < 100ms);
        CHECK(row(engine, id).record.completedBytes > 0);
    }
    {
        FileSink file(t.path / "resume.bin.jc!", FileSink::Open::Resume);
        auto recovered = SidecarMeta::recover(file);
        CHECK(recovered && !recovered->sealed.empty() && recovered->sequence >= 2);
    }
    {
        LiveDownloadEngine engine(db);
        CHECK(row(engine, id).record.status == JobStatus::Paused);
        engine.setSpeedMode(SpeedLimitMode::Unlimited);
        auto refresh = req;
        refresh.fileName = "resume.bin";
        refresh.url = http.server.url() + "different";
        refresh.startMode = StartMode::Manual;
        const auto partial = readFile(t.path / "resume.bin.jc!");
        CHECK(engine.updateJobProperties(id, refresh));
        engine.startJobs({id});
        waitStatus(engine, id, JobStatus::Error);
        CHECK(row(engine, id).record.lastError.find("preserved") != std::string::npos);
        CHECK(readFile(t.path / "resume.bin.jc!") == partial);
        refresh.url = http.server.url() + "slow?new-link";
        CHECK(engine.updateJobProperties(id, refresh));
        engine.startJobs({id});
        waitStatus(engine, id, JobStatus::Completed);
        CHECK(readFile(t.path / "resume.bin") == http.data);
        CHECK(std::ranges::any_of(engine.jobLogs(id),
                                  [](auto& log) { return log.message == "Rollback verified"; }));
        req.fileName = "interrupt.bin";
        id = engine.addJob(req).value();
        waitFor([&] { return row(engine, id).record.completedBytes > 0; });
    }
    {
        FileSink file(t.path / "interrupt.bin.jc!", FileSink::Open::Resume);
        auto recovered = SidecarMeta::recover(file);
        CHECK(recovered && !recovered->sealed.empty());
        file.write(recovered->sealed.front().end - 1, std::string(1, static_cast<char>(255)));
        file.sync();
    }
    {
        LiveDownloadEngine engine(db);
        engine.startJobs({id});
        waitStatus(engine, id, JobStatus::Error);
        CHECK(row(engine, id).record.lastError.find("Rollback") != std::string::npos);
    }
}
AddJobRequest localRequest(const Temp& t, Http& http, const std::string& path) {
    AddJobRequest request;
    request.url = http.server.url() + path;
    request.fileName = "test.bin";
    request.saveDir = utf8(t.path);
    request.expectedSha256 = nuski::core::sha256Hex(http.data);
    request.splits = 1;
    return request;
}
void stalledJet(Http& http) {
    Temp t;
    LiveDownloadEngine engine(t.path / "db");
    auto prefs = engine.settings();
    prefs.minSegmentKb = 2048; // Exactly two leases. Neither can be split again.
    prefs.maxRetries = 0;
    engine.updateSettings(prefs);
    auto req = localRequest(t, http, "stall");
    req.splits = 2;
    auto id = engine.addJob(req).value();
    waitFor([&] {
        auto view = row(engine, id);
        return view.activeJets == 1 && view.record.completedBytes >= http.data.size() / 2;
    });
    waitStatus(engine, id, JobStatus::Completed);
    CHECK(http.stalledRequests == 2);
    CHECK(std::ranges::any_of(engine.jobLogs(id), [](const auto& entry) {
        return entry.message == "Reassigned stalled range";
    }));
}
void rotatingProxies(Http& http) {
    Temp t;
    std::atomic<int> first{}, second{};
    auto tunnel = [&](Peer& peer, std::atomic<int>& hits) {
        auto connect = peer.readUntil("\r\n\r\n");
        CHECK(connect.starts_with("CONNECT 127.0.0.1:" + std::to_string(http.server.listener.port) +
                                  " HTTP/1.1\r\n"));
        ++hits;
        CHECK(peer.sendText("HTTP/1.1 200 Connection Established\r\n\r\n"));
        http.handle(peer);
    };
    Server left([&](Peer& peer) { tunnel(peer, first); });
    Server right([&](Peer& peer) { tunnel(peer, second); });
    LiveDownloadEngine engine(t.path / "db");
    ProxyProfile a;
    a.type = ProxyType::Http;
    a.host = "127.0.0.1";
    a.id = "left";
    a.port = left.listener.port;
    auto b = a;
    b.id = "right";
    b.port = right.listener.port;
    engine.saveProxies({a, b});
    auto prefs = engine.settings();
    prefs.minSegmentKb = 1024;
    engine.updateSettings(prefs);
    auto req = localRequest(t, http, "proxy");
    req.multiProxy = true;
    req.splits = 4;
    auto id = engine.addJob(req).value();
    waitStatus(engine, id, JobStatus::Completed);
    CHECK(first == 3 && second == 2); // Probe and two jets on the first proxy.
}
void collision(Http& http) {
    Temp t;
    LiveDownloadEngine engine(t.path / "db");
    auto prefs = engine.settings();
    prefs.collisionPolicy = FileCollisionPolicy::Stop;
    engine.updateSettings(prefs);
    auto req = localRequest(t, http, "slow");
    auto id = engine.addJob(req).value();
    waitStatus(engine, id, JobStatus::Downloading);
    // Introduce the collision after openStage's preflight.
    auto final = t.path / req.fileName;
    std::ofstream(final) << "occupied";
    waitStatus(engine, id, JobStatus::Error);
    CHECK(readFile(final) == "occupied");
    CHECK(fs::exists(t.path / "test.bin.jc!.fgm"));
    CHECK(row(engine, id).record.verifiedSha256 == req.expectedSha256);
    auto db = t.path / "retry.fgdb";
    CHECK(engine.saveDatabaseAs(db));
    CHECK(engine.openDatabase(db));
    fs::remove(final);
    engine.startJobs({id});
    waitStatus(engine, id, JobStatus::Completed);
    CHECK(readFile(final) == http.data);
    CHECK(!fs::exists(t.path / "test.bin.jc!.fgm"));

    const auto moved = t.path / "moved.bin";
    fs::rename(final, moved);
    std::ofstream(final, std::ios::binary) << std::string(http.data.size(), 'x');
    CHECK(!engine.relocateFile(id, final));
    CHECK(engine.relocateFile(id, moved));
    CHECK(row(engine, id).record.fileName == "moved.bin");

    req.duplicate = DuplicatePolicy::Replace;
    req.expectedSha256 = std::string(64, '0');
    CHECK(engine.addJob(req).value() == id);
    waitStatus(engine, id, JobStatus::Error);
    CHECK(readFile(moved) == http.data);
    CHECK(readFile(final) == std::string(http.data.size(), 'x'));
}
void restartPartial(Http& http) {
    Temp t;
    LiveDownloadEngine engine(t.path / "db");
    auto req = localRequest(t, http, "slow");
    auto id = engine.addJob(req).value();
    auto stage = fs::canonical(t.path) / "test.bin.jc!";
    for (int i = 0; i < 2; ++i) {
        waitFor([&] {
            auto job = row(engine, id).record;
            return job.status == JobStatus::Downloading && job.completedBytes > 0;
        });
        engine.pauseJobs({id});
        waitStatus(engine, id, JobStatus::Paused);
        CHECK(row(engine, id).record.stagingPath == utf8(stage));
        CHECK(fs::exists(stage) && fs::exists(t.path / "test.bin.jc!.fgm"));
        engine.downloadAgain({id, id});
        engine.downloadAgain({id});
    }
    waitStatus(engine, id, JobStatus::Completed);
    CHECK(readFile(t.path / req.fileName) == http.data);
    for (auto& entry : fs::directory_iterator(t.path))
        CHECK(entry.path().extension() != ".jc!" && entry.path().extension() != ".fgm");
}
void scheduledTransfer(Http& http) {
    Temp t;
    LiveDownloadEngine engine(t.path / "db");
    auto prefs = engine.settings();
    auto& schedule = prefs.schedule;
    schedule.enabled = true;
    schedule.startHour = 0;
    schedule.weekdays.fill(false);
    prefs.speedLimitMode = SpeedLimitMode::Automatic;
    engine.updateSettings(prefs);
    auto req = localRequest(t, http, "slow");
    req.startMode = StartMode::Scheduled;
    auto id = engine.addJob(req).value();
    CHECK(row(engine, id).record.status == JobStatus::Scheduled);
    schedule.weekdays.fill(true);
    engine.updateSettings(prefs);
    waitStatus(engine, id, JobStatus::Downloading);
    waitFor([&] { return row(engine, id).record.completedBytes > 0; });
    schedule.stopEnabled = true;
    schedule.weekdays.fill(false);
    engine.updateSettings(prefs);
    waitStatus(engine, id, JobStatus::Scheduled);
    CHECK(row(engine, id).activeJets == 0 && fs::exists(t.path / "test.bin.jc!.fgm"));
    schedule.stopEnabled = false;
    schedule.weekdays.fill(true);
    engine.updateSettings(prefs);
    waitStatus(engine, id, JobStatus::Completed);
    CHECK(std::ranges::count_if(engine.jobSpeedHistory(id),
                                [](const auto& sample) { return sample.speedKbps > 256.; }) >= 4);
}
void ftpTests(Http& http) {
    Temp t;
    const std::string data = "ftp test";
    Server ftp([&](Peer& p) {
        std::unique_ptr<Listener> passive;
        p.sendText("220 Welcome\r\n");
        while (true) {
            auto cmd = p.readUntil("\r\n");
            if (cmd.empty()) return;
            if (cmd.starts_with("USER"))
                p.sendText("331 Password\r\n");
            else if (cmd.starts_with("PASS"))
                p.sendText("230 OK\r\n");
            else if (cmd.starts_with("FEAT"))
                p.sendText("211-Features\r\n MLST\r\n REST STREAM\r\n211 End\r\n");
            else if (cmd.starts_with("TYPE"))
                p.sendText("200 OK\r\n");
            else if (cmd.starts_with("SIZE"))
                p.sendText("213 8\r\n");
            else if (cmd.starts_with("MDTM"))
                p.sendText("213 20250101000000\r\n");
            else if (cmd.starts_with("EPSV")) {
                passive = std::make_unique<Listener>();
                p.sendText("229 Passive (|||" + std::to_string(passive->port) + "|)\r\n");
            } else {
                CHECK(passive && (cmd.starts_with("RETR") || cmd.starts_with("MLSD")));
                p.sendText("150 Transfer\r\n");
                {
                    Peer channel(passive->acceptOne());
                    channel.sendText(cmd.starts_with("RETR") ? data
                                                             : "type=file;size=8; file.bin\r\n");
                }
                p.sendText("226 Done\r\n");
                return;
            }
        }
    });
    LiveDownloadEngine engine(t.path / "db");
    for (auto& url : {ftp.url(true), http.server.url()}) {
        std::promise<SiteBrowseResult> promise;
        auto result = promise.get_future();
        engine.browseSite(url, "", "",
                          [&](SiteBrowseResult r) { promise.set_value(std::move(r)); });
        CHECK(result.wait_for(4s) == std::future_status::ready);
        auto listing = result.get();
        CHECK(!listing.error && listing.entries.size() == 1 &&
              listing.entries.front().fullUrl == url + "file.bin");
    }
    AddJobRequest r;
    r.url = ftp.url(true) + "file.bin";
    r.saveDir = utf8(t.path);
    auto id = engine.addJob(r).value();
    waitStatus(engine, id, JobStatus::Completed);
    CHECK(readFile(t.path / "file.bin") == data);
}
} // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    WSADATA wsa{};
    CHECK(WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
#else
    std::signal(SIGPIPE, SIG_IGN);
#ifdef __linux__
    unsetenv("DBUS_SESSION_BUS_ADDRESS");
#endif
#endif
    offline();
    if (!(argc > 1 && std::string_view(argv[1]) == "--offline")) {
#ifndef _WIN32
        auto probe = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (probe == -1 && (errno == EPERM || errno == EACCES)) {
            std::cerr << "Loopback sockets denied by sandbox" << std::endl;
            return 77;
        }
        CHECK(probe != -1);
        dispose(probe);
#endif
        Http http;
        httpTests(http);
        resumeTests(http);
        stalledJet(http);
        rotatingProxies(http);
        collision(http);
        restartPartial(http);
        scheduledTransfer(http);
        ftpTests(http);
    }
#ifdef _WIN32
    WSACleanup();
#endif
}
