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
using namespace nuskiget;
namespace fs = std::filesystem;
namespace agent = nuski::agent;
namespace ui = nuski::ui;
using Application = nuski::app::Application;
using namespace nuskiget::cli;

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
    return executable.parent_path() / "nuskiget-nmhost.exe";
#else
    return executable.parent_path() / "nuskiget-nmhost";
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
    data->categories = {{"maps", "cat/completed", "Maps", "~/Downloads/Maps", false, 0},
                        {"docs", "cat/completed", "Documents", "~/Downloads/Documents", false, 1}};
    constexpr std::uint64_t mib = 1024ull * 1024ull;
    data->jobs.reserve(10);
    auto add = [&](std::string name, std::string url, std::string category, std::string saveDir,
                   JobStatus status, std::uint64_t sizeMib, std::uint64_t doneMib,
                   std::uint32_t splits, std::string collection, std::string tags,
                   std::string expectedHash = {}, bool verified = false) -> JobRowView & {
        auto &row = data->jobs.emplace_back();
        auto &job = row.record;
        job.queueOrder = data->jobs.size();
        job.id = name;
        job.fileName = name;
        job.url = std::move(url);
        job.categoryId = std::move(category);
        job.saveDir = std::move(saveDir);
        job.status = status;
        job.resume = ResumeSupport::Supported;
        job.totalBytes = sizeMib * mib;
        job.completedBytes = doneMib * mib;
        job.targetSplits = splits;
        job.collection = std::move(collection);
        job.tags = std::move(tags);
        job.expectedSha256 = expectedHash;
        if (verified)
            job.verifiedSha256 = expectedHash;
        job.elapsedMs = doneMib * 68;
        row.percent = 100.0 * static_cast<double>(doneMib) / static_cast<double>(sizeMib);
        if (status == JobStatus::Queued)
            ++data->queuedJobCount;
        if (status == JobStatus::Completed) {
            job.completedEpochSec = 1787628600;
            row.updateStatus = verified ? "Up to date (SHA-256 verified)" : "Up to date";
            row.extents.push_back({0, job.totalBytes, job.totalBytes, job.totalBytes,
                                   job.totalBytes, 0, 1, ExtentState::Sealed});
        }
        return row;
    };

    auto &ubuntu =
        add("Ubuntu-24.04.2-desktop-amd64.iso",
            "https://releases.example.org/ubuntu/24.04.2/Ubuntu-24.04.2-desktop-amd64.iso",
            "cat/software", "~/Downloads/Software", JobStatus::Downloading, 5888, 3769, 4,
            "Linux Releases 2026", "iso, lts, linux",
            "a7d4e9c1b28f6043d51908e7c3f2a4b6d8e01f23456789abcdef0123456789ab", false);
    ubuntu.record.priority = 2;
    ubuntu.record.speedBps = 15155ull * 1024ull; // 14.8 MiB/s
    ubuntu.etaSec = 146;
    ubuntu.activeJets = 4;
    ubuntu.updateStatus = "Up to date (ETag verified)";
    ubuntu.record.mirrors = {
        {"https://us-west.example.org/ubuntu-24.04.2.iso", 18, 5888 * mib, true, ""},
        {"https://eu-central.example.org/ubuntu-24.04.2.iso", 42, 5888 * mib, true, ""},
        {"https://ap-east.example.org/ubuntu-24.04.2.iso", 114, 5888 * mib, true, ""},
        {"https://archive.example.org/ubuntu-24.04.2.iso", -1, kUnknownSize, false,
         "Unreachable (timed out)"}};
    // 4-jet partial extents totalling 3,769 MiB written (64%) across 5,888 MiB,
    // with active leased ranges and unleased free tails for the Jet Block Map.
    constexpr std::uint64_t jetWrittenMib[] = {1180, 1020, 870, 699};
    constexpr std::uint64_t jetLeasedMib[] = {1340, 1208, 1106, 964};
    for (std::uint32_t i = 0; i < 4; ++i) {
        const auto begin = static_cast<std::uint64_t>(i) * 1472ull * mib;
        const auto end = begin + 1472ull * mib;
        const auto written = begin + jetWrittenMib[i] * mib;
        const auto leaseEnd = begin + jetLeasedMib[i] * mib;
        ubuntu.extents.push_back(
            {begin, leaseEnd, written, written, written, i + 1, 1, ExtentState::Leased});
        ubuntu.extents.push_back(
            {leaseEnd, end, leaseEnd, leaseEnd, leaseEnd, 0, 1, ExtentState::Free});
    }

    auto &blender =
        add("Blender-4.4-OpenMovie-4K.tar.zst",
            "https://media.example.org/openmovie/Blender-4.4-OpenMovie-4K.tar.zst", "cat/game",
            "~/Downloads/Media", JobStatus::Downloading, 3200, 1216, 4, "Open Movies 4K",
            "3d, cinema, zst",
            "8c3e5a1d9b7f4026e81a3c5d7f9b0e2a4c6d8e0f1a2b3c4d5e6f7a8b9c0d1e2f", false);
    blender.record.speedBps = 9421ull * 1024ull; // 9.2 MiB/s
    blender.etaSec = 216;
    blender.activeJets = 4;
    constexpr std::uint64_t blenderWrittenMib[] = {368, 320, 288, 240};
    for (std::uint32_t i = 0; i < 4; ++i) {
        const auto begin = static_cast<std::uint64_t>(i) * 800ull * mib;
        const auto written = begin + blenderWrittenMib[i] * mib;
        blender.extents.push_back(
            {begin, begin + 800ull * mib, written, written, written, i + 1, 1,
             ExtentState::Leased});
    }

    add("Llama-3.3-70B-Q4_K_M.gguf",
        "https://models.example.org/weights/Llama-3.3-70B-Q4_K_M.gguf", "cat/software",
        "~/Downloads/Models", JobStatus::Paused, 41200, 21424, 6, "Local Models", "llm, gguf, q4",
        "7f2a9c4e1b8d3065a4c2e8f0b1d3a5c7e9f1b3d5a7c9e1f3b5d7a9c1e3f5b7d9", false);
    add("Vulkan-SDK-1.4.304.tar.xz",
        "https://sdk.example.org/vulkan/Vulkan-SDK-1.4.304.tar.xz", "cat/driver",
        "~/Downloads/Drivers", JobStatus::Queued, 486, 0, 4, "Graphics SDK", "vulkan, sdk",
        "1f4a7c9e2b5d8036f1a2c3d4e5f60718293a4b5c6d7e8f90a1b2c3d4e5f60718", false);
    add("Mesa-25.1-drivers.zip", "https://drivers.example.org/mesa/Mesa-25.1-drivers.zip",
        "cat/driver", "~/Downloads/Drivers", JobStatus::Queued, 198, 0, 4, "Graphics SDK",
        "mesa, opengl, vulkan");
    auto &pnw = add("Pacific-Northwest.mbtiles",
                    "https://maps.example.org/tiles/Pacific-Northwest.mbtiles", "maps",
                    "~/Downloads/Maps", JobStatus::Completed, 4096, 4096, 4, "Offline Cartography",
                    "mbtiles, gis, pnw, verified",
                    "4f9c2e8a71b05d6c3e9a1f4b8c2d7e5a0b3c6d9e1f2a4b6c8d0e2f4a6b8c0d1e", true);
    pnw.record.priority = 2;
    add("Studio-2026.3.zip", "https://releases.example.org/studio/Studio-2026.3.zip",
        "cat/software", "~/Downloads/Software", JobStatus::Completed, 872, 872, 4,
        "Creative Suite", "studio, release",
        "5b2d9e4f1a8c3076b4e2d8f1a9c5e3b7d1f4a8c2e6b0d3f7a1c5e9b2d6f0a4c8", true);
    add("Cascade-Recordings-24bit.flac",
        "https://audio.example.org/sessions/Cascade-Recordings-24bit.flac", "cat/mp3",
        "~/Downloads/Audio", JobStatus::Paused, 340, 241, 4, "Field Audio", "flac, 24bit, stereo");
    add("Field-Guide-Manual.pdf", "https://docs.example.org/guides/Field-Guide-Manual.pdf", "docs",
        "~/Downloads/Documents", JobStatus::Completed, 48, 48, 4, "Reference Manuals",
        "pdf, manual", "9a1c3e5f7b9d1024c6e8a0b2d4f6a8c0e2b4d6f8a0c2e4b6d8f0a2c4e6b8d0f2", true);
    add("Camera-Tools-v2.8.zip", "https://downloads.example.org/tools/Camera-Tools-v2.8.zip",
        "cat/software", "~/Downloads/Software", JobStatus::Completed, 94, 94, 4,
        "Imaging Utilities", "raw, cli, tools",
        "2d4f6a8c0e1b3579d1f3a5c7e9b1d3f5a7c9e1b3d5f7a9c1e3b5d7f9a1c3e5b7", true);

    data->activeJobCount = 2;
    data->totalSpeedBps = data->jobs[0].record.speedBps + data->jobs[1].record.speedBps;
    for (int i = 0; i < 240; ++i) {
        const double ramp = i < 18 ? (0.45 + 0.55 * (static_cast<double>(i) / 18.0)) : 1.0;
        const double dip = (i > 132 && i < 156)
                               ? -4800.0 * std::sin(static_cast<double>(i - 132) * 3.14159265 / 24.0)
                               : 0.0;
        const double wave = 1650.0 * std::sin(i * 0.09) + 720.0 * std::sin(i * 0.43) +
                            310.0 * std::cos(i * 1.15);
        const double speed = std::max(2400.0, (22600.0 + wave + dip) * ramp);
        data->globalSpeedHistory.push_back({i * 0.25, speed});
    }
    return data;
}

void capture(WorkbenchWindow &host, agent::AgentBridge &bridge, const fs::path &dir) {
    fs::create_directories(dir);
    const auto savedSettings = host.engine.settings();

    struct SceneTheme {
        const char *mode = "dark";
        const char *lightTheme = "daylight";
        const char *darkTheme = "midnight";
        const char *accent = "default";
        const char *interfaceStyle = "standard";
        const char *buttonStyle = "classic";
        const char *density = "standard";
        bool compactDesktop = false;
    };
    auto applyScene = [&](const SceneTheme &theme) {
        auto s = host.engine.settings();
        s.themeMode = theme.mode;
        s.lightTheme = theme.lightTheme;
        s.darkTheme = theme.darkTheme;
        s.accentColor = theme.accent;
        s.interfaceStyle = theme.interfaceStyle;
        s.buttonStyle = theme.buttonStyle;
        s.uiDensity = theme.density;
        s.compactDesktop = theme.compactDesktop;
        s.graphScaleKbps = 28672;
        s.showGraphInDropZone = true;
        s.showGridLines = true;
        host.engine.updateSettings(s);
        host.applySettings();
    };

    host.refresh(demo());
    // Keep status, filename, progress, speed, and 4-jet counts crisp at 1280x820.
    host.queue.invoke([](auto &panel) {
        auto columns = panel.list.saveColumnState();
        for (auto &column : columns) {
            column.visible = column.key == "status" || column.key == "name" ||
                             column.key == "size" || column.key == "completed" ||
                             column.key == "percent" || column.key == "speed" ||
                             column.key == "jets";
            if (column.key == "status")
                column.width = 128.f;
            else if (column.key == "name")
                column.width = 256.f;
            else if (column.key == "size")
                column.width = 96.f;
            else if (column.key == "completed")
                column.width = 112.f;
            else if (column.key == "percent")
                column.width = 104.f;
            else if (column.key == "speed")
                column.width = 106.f;
            else if (column.key == "jets")
                column.width = 70.f;
        }
        panel.list.restoreColumnState(columns);
    });

    auto *chart = dynamic_cast<nuski::canvas::ChartView *>(host.find("transfer.speed"));
    auto *log = dynamic_cast<ui::TableView *>(host.find("log.rows"));
    auto *details = dynamic_cast<ui::TableView *>(host.find("detail.rows"));
    auto *mirrors = dynamic_cast<ui::TableView *>(host.find("mirrors.rows"));
    auto *tabs = dynamic_cast<ui::TabBar *>(host.find("transfer.tabs"));
    if (!chart || !log || !details || !mirrors || !tabs || !host.current())
        throw std::runtime_error("Missing transfer inspector");

    auto samples = std::make_shared<std::vector<nuski::canvas::Sample>>();
    for (auto sample : host.snapshot->globalSpeedHistory)
        samples->push_back({sample.timeSec, sample.speedKbps});
    auto ceiling = std::make_shared<const std::vector<nuski::canvas::Sample>>(
        std::initializer_list<nuski::canvas::Sample>{{-1.0, 28672.0}, {61.0, 28672.0}});
    auto seedChart = [&] {
        chart->setSeries(
            {{"KiB/s", samples},
             {"", ceiling, {0, 0, 0, 0}, nuski::canvas::ChartType::Area}});
        chart->setRange({0.0, 60.0});
    };
    auto selectJob = [&](std::size_t row) {
        host.queue.invoke([row](auto &panel) { panel.list.selectRow(row); });
        host.updateInspector();
    };
    auto save = [&](agent::AgentBridge &view, const char *name) {
        if (!view.screenshot(dir / name))
            throw std::runtime_error(std::string("Cannot save ") + name);
    };

    // 1. Midnight dark workbench (Downloads + Graph & Jet Block Map)
    SceneTheme midnight;
    applyScene(midnight);
    host.dock->setActivePanel("queue");
    selectJob(0);
    tabs->select(0);
    seedChart();
    save(bridge, "workbench_dark.png");

    // 2. Daylight light workbench
    SceneTheme daylight;
    daylight.mode = "light";
    daylight.lightTheme = "daylight";
    applyScene(daylight);
    seedChart();
    save(bridge, "workbench_light.png");

    // 3 & 4. Floating Drop Zone (Midnight dark & Daylight light, 260x112)
    host.showDropZone();
    {
        auto *zone = host.app.session(host.dropZone());
        if (!zone)
            throw std::runtime_error("Cannot open drop zone");
        agent::AgentBridge drop(zone->root(), zone->context(), 260, 112);
        applyScene(midnight);
        save(drop, "drop_zone_dark.png");
        applyScene(daylight);
        save(drop, "drop_zone_light.png");
    }
    if (auto handle = host.dropZone(); host.app.session(handle)) {
        host.app.close(handle);
        host.app.loop().runOnce();
    }

    // 5. Compact Classic + Nord dark + Live Log tab (4 jets color-coded)
    SceneTheme compactNord;
    compactNord.mode = "dark";
    compactNord.darkTheme = "nord";
    compactNord.density = "compact";
    compactNord.compactDesktop = true;
    applyScene(compactNord);
    selectJob(0);
    tabs->select(1);
    log->setRows({
        {"[STATE]", "Job",
         "Resuming Ubuntu-24.04.2-desktop-amd64.iso with 4 jets (5,888 MiB, SHA-256 armed)"},
        {"[CMD]", "Jet 1",
         "GET /ubuntu/24.04.2/Ubuntu-24.04.2-desktop-amd64.iso  Range: bytes=0-1543503871"},
        {"[SRV]", "Jet 1",
         "HTTP/1.1 206 Partial Content  Accept-Ranges: bytes  ETag: \"67b4a9-170000000\""},
        {"[CMD]", "Jet 2",
         "GET /ubuntu/24.04.2/Ubuntu-24.04.2-desktop-amd64.iso  Range: bytes=1543503872-3087007743"},
        {"[SRV]", "Jet 2", "HTTP/1.1 206 Partial Content  via us-west.example.org (18 ms)"},
        {"[ERR]", "Jet 3",
         "TLS peer reset on archive.example.org — failing over to eu-central.example.org"},
        {"[CMD]", "Jet 3",
         "GET /ubuntu/24.04.2/Ubuntu-24.04.2-desktop-amd64.iso  Range: bytes=3087007744-4630511615"},
        {"[SRV]", "Jet 3", "HTTP/1.1 206 Partial Content  via eu-central.example.org (42 ms)"},
        {"[CMD]", "Jet 4",
         "GET /ubuntu/24.04.2/Ubuntu-24.04.2-desktop-amd64.iso  Range: bytes=4630511616-6174015487"},
        {"[SRV]", "Jet 4", "HTTP/1.1 206 Partial Content  via ap-east.example.org (114 ms)"},
        {"[STATE]", "Job", "All 4 jets streaming at 14.8 MiB/s — extent journal synced (.ngm)"}});
    save(bridge, "workbench_compact_dark.png");

    // 6. Site Explorer (Midnight dark)
    applyScene(midnight);
    tabs->select(0);
    seedChart();
    host.dock->setActivePanel("site");
    auto *siteViews = host.find("site.views");
    auto *siteUrl = dynamic_cast<ui::LineEdit *>(host.find("site.url"));
    auto *siteFolders = dynamic_cast<ui::TreeView *>(host.find("site.folders"));
    auto *siteFiles = dynamic_cast<ui::TableView *>(host.find("site.files"));
    auto *siteLog = dynamic_cast<ui::TableView *>(host.find("site.log"));
    if (!siteViews || !siteUrl || !siteFolders || !siteFiles || !siteLog)
        throw std::runtime_error("Missing site explorer controls");
    const auto savedSiteViewsHeight = siteViews->preferred.height;
    const auto savedSiteLogHeight = siteLog->preferred.height;
    const auto savedSiteLogHeader = siteLog->headerHeight();
    const auto savedSiteLogRow = siteLog->rowHeight();
    const auto savedSiteFilesCols = siteFiles->saveColumnState();
    const auto savedSiteLogCols = siteLog->saveColumnState();
    siteViews->preferred.height = 132.f;
    siteLog->preferred.height = 102.f;
    siteLog->setHeaderHeight(28.f);
    siteLog->setRowHeight(24.f);
    {
        auto cols = savedSiteFilesCols;
        for (auto &c : cols) {
            if (c.key == "name")
                c.width = 340.f;
            else if (c.key == "size")
                c.width = 110.f;
            else if (c.key == "permissions")
                c.width = 140.f;
        }
        siteFiles->restoreColumnState(cols);
        auto logCols = savedSiteLogCols;
        for (auto &c : logCols) {
            if (c.key == "kind")
                c.width = 84.f;
            else if (c.key == "jet")
                c.width = 76.f;
            else if (c.key == "entry")
                c.width = 640.f;
        }
        siteLog->restoreColumnState(logCols);
    }
    siteUrl->setText("https://mirrors.example.org/pub/releases/2026/");
    {
        ui::TreeView::Node root;
        root.id = "https://mirrors.example.org/pub/";
        root.label = "example.org";
        root.expanded = true;

        ui::TreeView::Node releases;
        releases.id = "https://mirrors.example.org/pub/releases/";
        releases.label = "releases";
        releases.expanded = true;

        ui::TreeView::Node y2026;
        y2026.id = "https://mirrors.example.org/pub/releases/2026/";
        y2026.label = "2026";
        y2026.expanded = true;

        ui::TreeView::Node iso;
        iso.id = "https://mirrors.example.org/pub/releases/2026/iso/";
        iso.label = "iso";
        y2026.children.push_back(std::move(iso));

        releases.children.push_back(std::move(y2026));
        root.children.push_back(std::move(releases));

        siteFolders->setRoots({std::move(root)});
        siteFolders->selectId("https://mirrors.example.org/pub/releases/2026/");
    }
    siteFiles->setRows({{"iso/", "Folder", "drwxr-xr-x"},
                        {"Ubuntu-24.04.2-desktop-amd64.iso", "5888 MiB", "-rw-r--r--"},
                        {"Blender-4.4-OpenMovie-4K.tar.zst", "3200 MiB", "-rw-r--r--"},
                        {"Vulkan-SDK-1.4.304.tar.xz", "486 MiB", "-rw-r--r--"},
                        {"Mesa-25.1-drivers.zip", "198 MiB", "-rw-r--r--"},
                        {"SHA256SUMS", "4 KiB", "-rw-r--r--"}});
    siteFiles->selectRow(1);
    siteFiles->scrollTo(0.f, 0.f);
    siteLog->setRows({{"[STATE]", "Site", "Connected to mirrors.example.org:443 (TLS 1.3)"},
                      {"[CMD]", "Site", "GET /pub/releases/2026/ HTTP/1.1  Host: mirrors.example.org"},
                      {"[SRV]", "Site", "HTTP/1.1 200 OK  Indexed 1 directory and 5 files (9,772 MiB)"}});
    siteLog->scrollTo(0.f, 0.f);
    save(bridge, "site_explorer_dark.png");
    siteViews->preferred.height = savedSiteViewsHeight;
    siteLog->preferred.height = savedSiteLogHeight;
    siteLog->setHeaderHeight(savedSiteLogHeader);
    siteLog->setRowHeight(savedSiteLogRow);
    siteFiles->restoreColumnState(savedSiteFilesCols);
    siteLog->restoreColumnState(savedSiteLogCols);
    host.dock->setActivePanel("queue");

    // 7 & 8. Options dialog (General & Appearance tabs, Midnight dark)
    applyScene(midnight);
    tabs->select(0);
    seedChart();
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

    // 9. HTML Link Grabber dialog (8 realistic example.org links, all selected)
    host.input =
        "<a href=\"https://dl.example.org/ubuntu-24.04-amd64.iso\">Ubuntu AMD64</a>\n"
        "<a href=\"https://dl.example.org/ubuntu-24.04-arm64.iso\">Ubuntu ARM64</a>\n"
        "<a href=\"https://dl.example.org/vulkan-sdk-1.4.304.tar.xz\">Vulkan SDK</a>\n"
        "<a href=\"https://dl.example.org/openmovie-4k.tar.zst\">OpenMovie 4K</a>\n"
        "<a href=\"https://dl.example.org/mesa-25.1-drivers.zip\">Mesa Drivers</a>\n"
        "<a href=\"https://dl.example.org/pnw-offline-maps.mbtiles\">PNW Maps</a>\n"
        "<a href=\"https://dl.example.org/release-notes-2026.pdf\">Release Notes</a>\n"
        "<a href=\"https://dl.example.org/SHA256SUMS.txt\">SHA-256 Checksums</a>";
    host.dialog("links");
    if (!host.top() || host.top()->semanticId != "dialog.links")
        throw std::runtime_error("Cannot open link grabber");
    auto *linksHtml = dynamic_cast<ui::LineEdit *>(host.top()->find("links.html"));
    auto *linksList = dynamic_cast<ui::TableView *>(host.top()->find("links.list"));
    auto *selectAll = dynamic_cast<ui::Button *>(host.top()->find("links.all"));
    if (!linksHtml || !linksList || !selectAll || linksList->rowCount() != 8)
        throw std::runtime_error("Link grabber preview incomplete");
    {
        auto cols = linksList->saveColumnState();
        for (auto &c : cols) {
            if (c.key == "name")
                c.width = 200.f;
            else if (c.key == "url")
                c.width = 285.f;
            else if (c.key == "size")
                c.width = 56.f;
            else if (c.key == "type")
                c.width = 54.f;
        }
        linksList->restoreColumnState(cols);
    }
    linksHtml->select(0, 0);
    if (!bridge.settle())
        throw std::runtime_error("Unstable link grabber frame");
    selectAll->activate(host.ctx());
    linksList->scrollTo(0.f, 0.f);
    save(bridge, "link_grabber_dark.png");
    host.close(host.ctx());

    // 10. Batch Wildcard Download dialog (16 expanded preview rows)
    host.dialog("batch");
    if (!host.top() || host.top()->semanticId != "dialog.batch")
        throw std::runtime_error("Cannot open batch download");
    auto *batchPattern = dynamic_cast<ui::LineEdit *>(host.top()->find("dialog.batch.pattern"));
    auto *batchFirst = dynamic_cast<ui::LineEdit *>(host.top()->find("dialog.batch.first"));
    auto *batchLast = dynamic_cast<ui::LineEdit *>(host.top()->find("dialog.batch.last"));
    auto *batchGroup = dynamic_cast<ui::LineEdit *>(host.top()->find("dialog.batch.group"));
    auto *batchPreview = dynamic_cast<ui::TableView *>(host.top()->find("dialog.batch.preview"));
    if (!batchPattern || !batchFirst || !batchLast || !batchGroup || !batchPreview)
        throw std::runtime_error("Missing batch dialog controls");
    batchFirst->setText("01");
    batchLast->setText("16");
    batchGroup->setText("Sentinel-2026");
    batchPattern->setText("https://cdn.example.org/datasets/sentinel-tile-(*).tar.zst");
    if (batchPreview->rowCount() != 16)
        throw std::runtime_error("Batch wildcard preview incomplete");
    batchPreview->selectRow(0);
    save(bridge, "batch_wildcard_dark.png");
    host.close(host.ctx());

    // 11. Nord dark + Teal accent + Sculpted + Pill (Detailed Info with verified SHA-256)
    SceneTheme nord;
    nord.mode = "dark";
    nord.darkTheme = "nord";
    nord.accent = "teal";
    nord.interfaceStyle = "sculpted";
    nord.buttonStyle = "pill";
    applyScene(nord);
    selectJob(5); // Pacific-Northwest.mbtiles (Completed, verified SHA-256)
    tabs->select(2);
    if (!bridge.settle())
        throw std::runtime_error("Unstable Nord Detailed Info frame");
    details->selectRow(8); // Verified SHA-256
    details->revealRow(9);
    save(bridge, "theme_nord_dark.png");

    // 12. Paper warm light + Amber accent + Soft (Mirrors tab with tested latencies)
    SceneTheme paper;
    paper.mode = "light";
    paper.lightTheme = "paper";
    paper.accent = "amber";
    paper.buttonStyle = "soft";
    applyScene(paper);
    selectJob(0); // Ubuntu ISO with 4 tested mirrors (18 ms, 42 ms, 114 ms, unreachable)
    tabs->select(3);
    mirrors->selectRow(0);
    save(bridge, "theme_paper_light.png");

    // 13. Solarized Dark + Modern Flat (Downloads + Graph & Jet Block Map)
    SceneTheme solarized;
    solarized.mode = "dark";
    solarized.darkTheme = "solarized_dark";
    solarized.buttonStyle = "modern_flat";
    applyScene(solarized);
    selectJob(0);
    tabs->select(0);
    seedChart();
    save(bridge, "theme_solarized_dark.png");

    // Clean up any open dialogs/windows and restore initial settings cleanly.
    while (host.top() && host.close(host.ctx())) {}
    if (auto handle = host.dropZone(); host.app.session(handle)) {
        host.app.close(handle);
        host.app.loop().runOnce();
    }
    host.input.clear();
    host.dock->setActivePanel("queue");
    tabs->select(0);
    host.engine.updateSettings(savedSettings);
    host.applySettings();
}

struct Scratch {
    fs::path dir = fs::temp_directory_path() / ("ng-" + nuski::core::uuidV4());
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
            options.data = bin / "NuskiGetData";
            if (options.endpoint.empty())
                options.endpoint =
                    nuski::core::StandardPaths::runtimeDir() /
                    ("ng-" + nuski::core::sha256Hex(utf8(options.data)).substr(0, 12)) / "ipc.sock";
        }
        switch (options.mode) {
        case Mode::Help:
            std::cout << usage;
            return 0;
        case Mode::Version:
            std::cout << "NuskiGet " NG_VERSION "\n";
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
        std::cerr << "NuskiGet: " << e.what() << '\n';
        return 1;
    }
}
