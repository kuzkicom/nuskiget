// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "app_controller.h"
#include "cli.h"
#include "core/pathsafe.h"
#include <thread>
#include <nuski/core/crypto.h>
#include "engine/live_download_engine.h"
#include "ipc_bridge.h"
#include "job_requests.h"
#include "nmhost/browser_installer.h"
#include "ui/panels.h"
#include "ui/workbench_window.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <nuski/agent/agent_bridge.h>
#include <nuski/core/fs.h>
#include <stdexcept>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

namespace {
using namespace fractureget;
namespace fs = std::filesystem;
namespace agent = nuski::agent;
namespace ui = nuski::ui;
using Application = nuski::app::Application;
using namespace fractureget::cli;

fs::path nativeHost() {
    fs::path executable;
    std::error_code ec;
#ifdef _WIN32
    std::wstring path(32768, L'\0');
    auto n = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (!n || n >= path.size())
        return {};
    executable = path.substr(0, n);
#elif defined(__APPLE__)
    std::uint32_t size{};
    _NSGetExecutablePath(nullptr, &size);
    std::string path(size, '\0');
    if (!size || _NSGetExecutablePath(path.data(), &size) != 0)
        return {};
    executable = fs::canonical(path.c_str(), ec);
#else
    executable = fs::read_symlink("/proc/self/exe", ec);
#endif
    if (ec || !executable.has_parent_path())
        return {};
#ifdef _WIN32
    return executable.parent_path() / "fractureget-nmhost.exe";
#else
    return executable.parent_path() / "fractureget-nmhost";
#endif
}

std::string browserStatus(const fs::path &host, bool install, std::size_t index = 0,
                          bool remove = false) {
    using namespace nmhost;
    std::error_code ec;
    if (!fs::is_regular_file(host, ec))
        return "Native messaging host not found";
    std::string status;
    for (auto [browser, name] : {std::pair{Browser::Chrome, "Chrome"},
                                 {Browser::Chromium, "Chromium"},
                                 {Browser::Edge, "Edge"},
                                 {Browser::Brave, "Brave"},
                                 {Browser::Firefox, "Firefox"}}) {
        if (install && index == static_cast<std::size_t>(browser)) {
            std::string error;
            bool changed = remove ? BrowserInstaller::uninstall(browser, &error)
                                  : BrowserInstaller::install(browser, host, &error);
            if (!changed)
                return error.empty() ? "Could not update browser integration" : error;
        }
        bool ok = BrowserInstaller::verify(browser, host);
        if (!status.empty())
            status += "  •  ";
        status += name;
        status += ok ? " registered" : " offline";
    }
    return status;
}

WorkbenchWindow &workbench(Application &app, IDownloadEngine &engine, bool headless,
                           const fs::path &data = {}) {
    auto handle = WorkbenchWindow::create(app, engine, headless,
                                          data.empty() ? fs::path{} : data / "workspace.json");
    auto *session = app.session(handle);
    if (!session)
        throw std::runtime_error(app.lastError());
    return static_cast<WorkbenchWindow &>(session->root());
}

int desktop(const Options &options) {
    bool connected{};
    if (IpcBridge::tryForwardCli(options.endpoint, options.urls, options.directory, &connected))
        return 0;
    if (connected)
        throw std::runtime_error("The running application did not accept the request");

    // Claim the endpoint before opening the catalog. On exit, stop dispatch
    // before the event loop, and destroy all sessions before the engine.
    std::optional<LiveDownloadEngine> storage;
    std::optional<AppController> controller;
    Application app;
    IpcBridge ipc(options.endpoint);
    auto &engine = storage.emplace(options.data);
    auto &handler = controller.emplace(engine);
    auto &host = workbench(app, handler, false, options.data);
    auto path = nativeHost();
    auto weak = nuski::WeakRef(host);
    host.browserStatus = browserStatus(path, false);
    host.installBrowser = [weak, path](std::size_t browser, bool remove) {
        weak.invoke([&](auto &window) {
            window.browserStatus = browserStatus(path, true, browser, remove);
            window.notify(window.browserStatus);
        });
    };
    ipc.start(app.loop(), [weak, &handler](const auto &request, auto reply) {
        if (!weak.invoke([&](auto &window) { handler.dispatch(window, request, reply); }))
            reply.finish("Application closing");
    });
    auto settings = engine.settings();
    if (!options.urls.empty()) {
        std::vector<AddJobRequest> jobs;
        for (const auto &url : options.urls) {
            auto &job = jobs.emplace_back();
            job.url = url;
            job.duplicate = DuplicatePolicy::Skip;
            job.splits = settings.defaultSplits;
            job.saveDir = options.directory;
        }
        if (!enqueue(engine, jobs))
            throw std::runtime_error("Could not add downloads");
    }
    if ((options.minimized || settings.startMinimized) && host.ctx().window)
        host.ctx().window->minimize();
    app.run();
    return 0;
}

void checkAudit(const agent::AuditReport &report) {
    if (report.passed && !report.incomplete && report.violations.empty())
        return;
    for (const auto &issue : report.violations)
        std::cerr << issue.semanticId << " " << issue.audit << " " << issue.message << '\n';
    throw std::runtime_error("Workbench audit failed " + report.incompleteReason);
}

void style(WorkbenchWindow &host, bool dark, bool compact) {
    auto settings = host.engine.settings();
    settings.themeMode = dark ? "dark" : "light";
    settings.compactDesktop = compact;
    host.engine.updateSettings(settings);
    host.applySettings();
}

void audit(WorkbenchWindow &host, agent::AgentBridge &bridge) {
    agent::SweepConfig sweep;
    sweep.widths = {960, 1280, 1600};
    sweep.height = 820;
    sweep.themes = {nuski::Theme::Daylight, nuski::Theme::Midnight};
    sweep.shrinkBreakingWidth = false;
    sweep.auditOptions.strictSemanticIds = true;
    sweep.auditOptions.checkDuplicateSemanticIds = true;
    for (bool compact : {false, true}) {
        style(host, false, compact);
        if (!bridge.settle())
            throw std::runtime_error("Unstable workbench frame");
        checkAudit(agent::runAudits(host, host.ctx(), bridge.committedFrame(), sweep.auditOptions));
        auto result = agent::runAuditSweep(host, host.ctx(), sweep);
        for (const auto &failure : result.failures)
            checkAudit(failure.report);
        if (!result.passed || result.truncated || result.configsEvaluated != 6)
            throw std::runtime_error("Incomplete workbench audit");
    }
    std::cout << "12 workbench configurations passed with zero violations\n";
}

std::shared_ptr<const WorkbenchSnapshot> demo() {
    auto data = std::make_shared<WorkbenchSnapshot>();
    data->revision = 100;
    data->categories = {{"maps", "cat/completed", "Maps", "", false, 0},
                        {"docs", "cat/completed", "Documents", "", false, 1}};
    constexpr std::uint64_t mib = 1024 * 1024;
    auto add = [&](std::string name, std::string category, JobStatus status, std::uint64_t size,
                   std::uint64_t done) {
        auto &row = data->jobs.emplace_back();
        auto &job = row.record;
        job.queueOrder = data->jobs.size();
        job.id = name;
        job.fileName = name;
        job.url = "https://downloads.example.org/" + name;
        job.categoryId = category;
        job.status = status;
        job.resume = ResumeSupport::Supported;
        job.totalBytes = size * mib;
        job.completedBytes = done * mib;
        job.targetSplits = 4;
        job.elapsedMs = done * 125;
        row.percent = 100. * static_cast<double>(done) / static_cast<double>(size);
        if (status == JobStatus::Queued)
            ++data->queuedJobCount;
        if (status == JobStatus::Completed)
            job.completedEpochSec = 1787628600;
    };
    add("Pacific-Northwest.mbtiles", "maps", JobStatus::Downloading, 4096, 2560);
    add("Studio-2026.3.zip", "cat/software", JobStatus::Queued, 872, 0);
    add("Terrain-shaders.tar.gz", "cat/game", JobStatus::Paused, 640, 224);
    add("Field-guide.pdf", "docs", JobStatus::Completed, 42, 42);
    add("Mesa-drivers.zip", "cat/driver", JobStatus::Queued, 192, 0);
    add("Olympic-trails.gpx", "maps", JobStatus::Completed, 3, 3);
    add("Cascade-recordings.flac", "cat/mp3", JobStatus::Paused, 120, 84);
    add("Camera-tools.zip", "cat/software", JobStatus::Completed, 68, 68);

    auto &active = data->jobs.front();
    data->activeJobCount = 1;
    data->totalSpeedBps = active.record.speedBps = 9 * mib;
    active.etaSec = 171;
    active.activeJets = 4;
    constexpr std::uint64_t offsets[] = {896, 576, 768, 320};
    for (std::uint32_t i = 0; i < 4; ++i) {
        auto begin = i * 1024 * mib;
        auto written = begin + offsets[i] * mib;
        active.extents.push_back(
            {begin, begin + 1024 * mib, written, written, written, i + 1, 1, ExtentState::Leased});
    }
    for (int i = 0; i < 240; ++i) {
        const double speed = 8390 + 1040 * std::sin(i * .11) + 420 * std::sin(i * .57) +
                             180 * std::cos(i * 1.3) - (i > 135 && i < 151 ? 2410 : 0);
        data->globalSpeedHistory.push_back({i * .25, speed});
    }
    return data;
}

void capture(WorkbenchWindow &host, agent::AgentBridge &bridge, const fs::path &dir) {
    fs::create_directories(dir);
    host.refresh(demo());
    // Keep speed and all four jets visible in the fixed-width preview.
    host.queue.invoke([](auto &panel) {
        auto columns = panel.list.saveColumnState();
        for (auto &column : columns)
            column.visible = column.key == "status" || column.key == "name" ||
                             column.key == "size" || column.key == "completed" ||
                             column.key == "percent" || column.key == "speed" ||
                             column.key == "jets";
        panel.list.restoreColumnState(columns);
    });
    // The live engine has no real transfers. Feed the inspector's per-job
    // controls from the same offline sample as the queue and drop zone.
    auto *chart = dynamic_cast<nuski::canvas::ChartView *>(host.find("transfer.speed"));
    auto *log = dynamic_cast<ui::TableView *>(host.find("log.rows"));
    auto *tabs = dynamic_cast<ui::TabBar *>(host.find("transfer.tabs"));
    if (!chart || !log || !tabs || !host.current())
        throw std::runtime_error("Missing transfer inspector");
    auto samples = std::make_shared<std::vector<nuski::canvas::Sample>>();
    for (auto sample : host.snapshot->globalSpeedHistory)
        samples->push_back({sample.timeSec, sample.speedKbps});
    chart->setSeries({{"KiB/s", samples}});
    chart->setRange({0, 60});
    auto save = [&](agent::AgentBridge &view, const char *name) {
        if (!view.screenshot(dir / name))
            throw std::runtime_error(std::string("Cannot save ") + name);
    };
    style(host, false, false);
    save(bridge, "workbench_light.png");
    style(host, true, false);
    save(bridge, "workbench_dark.png");
    host.showDropZone();
    auto *zone = host.app.session(host.dropZone());
    if (!zone)
        throw std::runtime_error("Cannot open drop zone");
    agent::AgentBridge drop(zone->root(), zone->context(), 260, 112);
    save(drop, "drop_zone_dark.png");

    style(host, true, true);
    tabs->select(1);
    log->setRows({{"[STATE]", "Job", "Resuming Pacific-Northwest.mbtiles with four connections"},
                  {"[CMD]", "Jet 1", "GET /Pacific-Northwest.mbtiles"},
                  {"[SRV]", "Jet 1", "HTTP/1.1 206 Partial Content"},
                  {"[ERR]", "Jet 3", "Connection closed by peer. Retrying in 5 seconds"},
                  {"[CMD]", "Jet 3", "Range: bytes=2952790016-3221225471"},
                  {"[SRV]", "Jet 3", "HTTP/1.1 206 Partial Content"},
                  {"[STATE]", "Job", "All four jets active"}});
    save(bridge, "workbench_compact_dark.png");

    style(host, true, false);
    host.dialog("options");
    if (!host.top() || host.top()->semanticId != "dialog.options")
        throw std::runtime_error("Cannot open options");
    save(bridge, "options_general_dark.png");
    auto *optionsTabs = dynamic_cast<ui::TabBar *>(host.top()->find("dialog.options.tabs"));
    if (!optionsTabs || optionsTabs->tabCount() != 10)
        throw std::runtime_error("Missing options tabs");
    optionsTabs->select(9);
    save(bridge, "options_appearance_dark.png");
    host.close(host.ctx());
}

struct Scratch {
    fs::path dir = fs::temp_directory_path() / ("fg-" + nuski::core::uuidV4());
    Scratch() {
        if (!fs::create_directory(dir))
            throw std::runtime_error("Cannot create temporary data directory");
    }
    ~Scratch() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

int download(const Options &options) {
    using Json = nuski::core::JsonValue;
    using namespace std::chrono_literals;
    if (!options.filename.empty() && sanitizeFilename(options.filename) != options.filename)
        throw std::invalid_argument("Choose a filename without a path");
    // Automation uses an independent catalog, with GUI post-actions disabled.
    Scratch scratch;
    LiveDownloadEngine engine(options.data.empty() ? scratch.dir : options.data / "automation");
    auto prefs = engine.settings();
    prefs.maxRetries = 3;
    prefs.retryDelaySec = 1;
    prefs.deleteJobOnComplete = false;
    prefs.collisionPolicy = FileCollisionPolicy::AutoRename;
    if (options.limit) {
        prefs.speedLimitMode = SpeedLimitMode::Manual;
        prefs.manualSpeedLimitKbps = options.limit;
    }
    engine.updateSettings(prefs);
    std::vector<AddJobRequest> jobs;
    for (const auto &url : options.urls) {
        auto &job = jobs.emplace_back();
        job.url = url;
        job.saveDir = options.directory.empty() ? utf8(fs::current_path()) : options.directory;
        job.fileName = options.filename;
        job.expectedSha256 = options.checksum;
        job.splits = options.connections ? options.connections : prefs.defaultSplits;
        job.collection = options.collection;
        if (!options.data.empty()) {
            job.requestId = nuski::core::sha256Hex(url + "\n" + job.saveDir + "\n" + job.fileName +
                                                   "\n" + job.expectedSha256);
        }
    }
    auto added = engine.addBatchJobs(jobs);
    if (!added)
        throw std::runtime_error(added.error().message);
    auto ids = added.value();
    engine.startJobs(ids);
    bool failed = false;
    while (!ids.empty()) {
        auto snapshot = engine.snapshot();
        for (const auto &row : snapshot->jobs) {
            const auto &j = row.record;
            if (j.status != JobStatus::Completed && j.status != JobStatus::Error &&
                j.status != JobStatus::Deleted)
                continue;
            if (!std::erase(ids, j.id))
                continue;
            const bool ok = j.status == JobStatus::Completed;
            failed |= !ok;
            Json out(Json::Object{{"id", j.id},
                                  {"ok", ok},
                                  {"folder", j.saveDir},
                                  {"file", j.fileName},
                                  {"bytes", static_cast<std::int64_t>(j.completedBytes)},
                                  {"sha256", j.verifiedSha256},
                                  {"error", j.lastError}});
            std::cout << out.serialize() << std::endl;
            if (ok && !options.data.empty())
                engine.deleteJobs({j.id}, true, false, false);
        }
        if (!ids.empty())
            std::this_thread::sleep_for(50ms);
    }
    return failed ? 1 : 0;
}

int headless(const Options &options) {
    Scratch scratch;
    LiveDownloadEngine engine(options.mode == Mode::Agent && !options.data.empty() ? options.data
                                                                                   : scratch.dir);
    nuski::EventLoop loop;
    Application app(loop);
    auto &host =
        workbench(app, engine, true, options.mode == Mode::Agent ? options.data : fs::path{});
    agent::AgentBridge bridge(host, host.ctx(), 1280, 820);
    if (options.mode == Mode::Audit)
        audit(host, bridge);
    else if (options.mode == Mode::Screenshots)
        capture(host, bridge, options.screenshots);
    else
        bridge.serveStdio(std::cin, std::cout);
    return 0;
}
} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t **argv) {
#else
int main(int argc, char **argv) {
#endif
    try {
        std::vector<std::string> args;
        for (int i = 1; i < argc; ++i)
#ifdef _WIN32
            args.push_back(utf8(argv[i]));
#else
            args.emplace_back(argv[i]);
#endif
        auto options = parse(args);
        if (options.portable) {
            auto bin = nativeHost().parent_path();
            if (bin.empty())
                throw std::runtime_error("Cannot locate portable folder");
            options.data = bin / "FractureGetData";
            if (options.endpoint.empty())
                options.endpoint =
                    nuski::core::StandardPaths::runtimeDir() /
                    ("fg-" + nuski::core::sha256Hex(utf8(options.data)).substr(0, 12)) / "ipc.sock";
        }
        switch (options.mode) {
        case Mode::Help:
            std::cout << usage;
            return 0;
        case Mode::Version:
            std::cout << "FractureGet " FG_VERSION "\n";
            return 0;
        case Mode::Download:
            return download(options);
        case Mode::Desktop:
            return desktop(options);
        default:
            return headless(options);
        }
    } catch (const std::invalid_argument &e) {
        std::cerr << e.what() << '\n' << usage;
        return 2;
    } catch (const std::exception &e) {
        std::cerr << "FractureGet: " << e.what() << '\n';
        return 1;
    }
}
