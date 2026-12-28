// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "platform/safe_open_and_scanner.h"
#include "ui/drop_zone_window.h"
#include "ui/icons.h"
#include "ui/panels.h"
#include "ui/workbench_window.h"
#include <fstream>
#include <iostream>
#include <nuski/agent/agent_bridge.h>
#include <nuski/core/fs.h>
#include <set>
#include <stdexcept>
namespace {
using namespace fractureget;
using namespace nuski;
void require(bool ok, std::string message) {
    if (!ok)
        throw std::runtime_error(message);
}
class MockDownloadEngine final : public IDownloadEngine {
  public:
    AppSettings settings_;
    std::shared_ptr<WorkbenchSnapshot> data = std::make_shared<WorkbenchSnapshot>();
    SnapshotCallback publish;
    NoticeCallback notice;
    BrowseCallback browse;
    std::vector<AddJobRequest> added, batch;
    std::vector<JobId> repeated;
    std::vector<ProxyProfile> profiles;
    std::vector<SiteLimitRule> sites;
    std::vector<LoginRule> accounts;
    std::vector<std::string> stored;
    std::shared_ptr<const WorkbenchSnapshot> snapshot() const override { return data; }
    MockDownloadEngine() {
        data->activeJobCount = 5;
        data->queuedJobCount = 515;
        data->totalSpeedBps = 1024 * 1024;
        for (int i = 0; i < 120; ++i)
            data->globalSpeedHistory.push_back({i * .25, 100. + (i * 17) % 180});
        data->categories = {{"cat/software", "cat/completed", "Software", "", false, 0},
                            {"docs", "cat/software", "Documents", "", false, 1}};
        for (int i = 0; i < 520; ++i) {
            JobRowView row;
            auto &r = row.record;
            r.id = "id" + std::to_string(i);
            r.queueOrder = i;
            r.fileName = "Archive-" + std::to_string(i) + ".zip";
            r.url = "https://example.org/" + r.fileName;
            r.resume = ResumeSupport::Supported;
            r.totalBytes = 16777216;
            if (i < 5) {
                r.completedBytes = r.totalBytes / 2;
                r.speedBps = 204800;
                row.activeJets = 2;
                row.percent = 50;
                r.status = JobStatus::Downloading;
                row.extents = {
                    {0, 8388608, 8388608, 8388608, 8388608, 0, 1, ExtentState::Sealed},
                    {8388608, 12582912, 8388608, 8388608, 8388608, 1, 2, ExtentState::Leased},
                    {12582912, 16777216, 12582912, 12582912, 12582912, 2, 3, ExtentState::Leased}};
            }
            if (i == 519) {
                r.status = JobStatus::Completed;
                r.completedEpochSec = 1234;
                r.categoryId = "docs";
                row.percent = 100;
            }
            data->jobs.push_back(std::move(row));
        }
    }
    std::vector<LogEntry> jobLogs(const JobId &) const override {
        return {{0, 0, LogCategory::State, "Started"},
                {1, 1, LogCategory::Command, "GET /archive"},
                {2, 1, LogCategory::Server, "Partial content"},
                {3, 2, LogCategory::Error, "Retry scheduled"}};
    }
    std::vector<SpeedSample> jobSpeedHistory(const JobId &id) const override {
        if (id == "id1")
            return {};
        return data->globalSpeedHistory;
    }
    AppSettings settings() const override { return settings_; }
    std::vector<DownloadRule> rules() const override { return {}; }
    std::vector<ProxyProfile> proxies() const override { return profiles; }
    std::vector<SiteLimitRule> siteLimits() const override { return sites; }
    std::vector<LoginRule> logins() const override { return accounts; }
    std::vector<SiteFavorite> favorites() const override { return {}; }
    void setSnapshotCallback(SnapshotCallback cb) override { publish = std::move(cb); }
    void setNoticeCallback(NoticeCallback cb) override { notice = std::move(cb); }
    Result<JobId> addJob(const AddJobRequest &req) override {
        added.push_back(req);
        return JobId("added");
    }
    Result<std::vector<JobId>> addBatchJobs(const std::vector<AddJobRequest> &items) override {
        batch = items;
        return std::vector<JobId>(items.size(), "added");
    }
    void startJobs(const std::vector<JobId> &) override {}
    void pauseJobs(const std::vector<JobId> &) override {}
    void startAll() override {}
    void pauseAll() override {}
    void deleteJobs(const std::vector<JobId> &, bool, bool, bool) override {}
    void restoreJobs(const std::vector<JobId> &) override {}
    void moveJobsToCategory(const std::vector<JobId> &, const CategoryId &, bool) override {}
    void moveQueueOrder(const std::vector<JobId> &, QueueMoveDir) override {}
    void increaseSplits(const std::vector<JobId> &) override {}
    void decreaseSplits(const std::vector<JobId> &) override {}
    Result<bool> renameJob(const JobId &, std::string_view) override {
        return Error{ErrorCode::InvalidArgument, 0, "Unsupported in mock"};
    }
    void updateComment(const JobId &, std::string) override {}
    Result<bool> updateJobProperties(const JobId &, const AddJobRequest &) override {
        return Error{ErrorCode::InvalidArgument, 0, "Unsupported in mock"};
    }
    void checkForUpdate(const std::vector<JobId> &) override {}
    void downloadAgain(const std::vector<JobId> &ids) override { repeated = ids; }
    void verifySha256(const JobId &) override {}
    void testMirrors(const JobId &) override {}
    void addMirror(const JobId &, std::string) override {}
    void removeMirror(const JobId &, std::size_t) override {}
    void clearJobLogs(const JobId &) override {}
    Result<CategoryId> createCategory(const CategoryId &, std::string, std::string) override {
        return Error{ErrorCode::InvalidArgument, 0, "Unsupported in mock"};
    }
    Result<bool> updateCategory(const CategoryRecord &, bool, bool) override {
        return Error{ErrorCode::InvalidArgument, 0, "Unsupported in mock"};
    }
    Result<bool> deleteCategory(const CategoryId &) override {
        return Error{ErrorCode::InvalidArgument, 0, "Unsupported in mock"};
    }
    void updateSettings(const AppSettings &next) override { settings_ = next; }
    void setSpeedMode(SpeedLimitMode) override {}
    void setManualSpeedLimitKbps(std::uint64_t) override {}
    void saveRules(std::vector<DownloadRule>) override {}
    void saveProxies(std::vector<ProxyProfile> items) override { profiles = std::move(items); }
    void saveSiteLimits(std::vector<SiteLimitRule> items) override { sites = std::move(items); }
    void saveLogins(std::vector<LoginRule> items) override { accounts = std::move(items); }
    void saveFavorites(std::vector<SiteFavorite>) override {}
    void storeSecret(const std::string &ref, const std::string &value) override {
        require(!ref.empty() && !value.empty(), "empty secret");
        stored.push_back(ref);
    }
    void browseSite(std::string, std::string, std::string, BrowseCallback cb) override {
        browse = std::move(cb);
    }
    Result<bool> saveDatabaseAs(const std::filesystem::path &) override {
        return Error{ErrorCode::InvalidArgument, 0, "Unsupported in mock"};
    }
    Result<bool> openDatabase(const std::filesystem::path &) override {
        return Error{ErrorCode::InvalidArgument, 0, "Unsupported in mock"};
    }
    Result<std::size_t> mergeDatabase(const std::filesystem::path &) override {
        return Error{ErrorCode::InvalidArgument, 0, "Unsupported in mock"};
    }
    Result<bool> exportUrlList(const std::filesystem::path &, const std::vector<JobId> &) override {
        return Error{ErrorCode::InvalidArgument, 0, "Unsupported in mock"};
    }
    Result<std::vector<std::string>> importUrlList(const std::filesystem::path &) override {
        return Error{ErrorCode::InvalidArgument, 0, "Unsupported in mock"};
    }
    Result<bool> exportHtmlReport(const std::filesystem::path &, const CategoryId &,
                                  bool) override {
        return Error{ErrorCode::InvalidArgument, 0, "Unsupported in mock"};
    }
    Result<bool> exportJobLog(const JobId &, const std::filesystem::path &) override {
        return Error{ErrorCode::InvalidArgument, 0, "Unsupported in mock"};
    }
    Result<JobId> importExistingFile(const std::filesystem::path &, const CategoryId &, std::string,
                                     std::string, bool) override {
        return Error{ErrorCode::InvalidArgument, 0, "Unsupported in mock"};
    }
    Result<std::size_t> importExistingFolder(const std::filesystem::path &, const CategoryId &,
                                             bool, bool) override {
        return Error{ErrorCode::InvalidArgument, 0, "Unsupported in mock"};
    }
};
namespace fs = std::filesystem;
struct Scratch {
    fs::path dir = fs::current_path() / ("workbench-" + core::uuidV4());
    Scratch() { require(fs::create_directory(dir), "scratch directory"); }
    ~Scratch() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};
void boundaries() {
    auto root = std::filesystem::current_path();
    for (auto suffix : {".EXE", ".bAt", ".Cmd", ".msi", ".lnk", ".desktop", ".app", ".command",
                        ".sh", ".vbs", ".js", ".ps1", ".bat. ", ".cmd:stream"})
        require(!SafeOpen::allowsAutoOpen(root / ("sample" + std::string(suffix))), suffix);
    require(SafeOpen::allowsAutoOpen(root / "book.pdf"), "safe document");
    for (auto exe : {"scanner.bat", "task.CmD", "CMD.EXE", "cmd", "PowerShell.Exe", "pwsh", "sh",
                     "bash", "python3", "python3.12", "python3.12.exe", "bash.exe", "env.exe",
                     "wscript.exe", "scanner.cmd. ", "perl", "cscript", "mshta.exe", "node"})
        require(!VirusScanner::allowedProgram(root / exe), exe);
    for (auto exe : {"shield.exe", "cmdscan.exe", "pyramid.exe", "envoy.exe"})
        require(VirusScanner::allowedProgram(root / exe), exe);
#ifndef _WIN32
    Scratch files;
    auto doc = files.dir / "test.pdf";
    auto link = files.dir / "link.pdf";
    std::ofstream(doc) << "test";
    fs::create_symlink(doc, link);
    require(!SafeOpen::open(link, true), "automatic symlink launch");
    fs::permissions(doc, fs::perms::owner_exec, fs::perm_options::add);
    require(!SafeOpen::open(doc, true), "automatic executable launch");
#endif
    auto file = root / "a & b (1).pdf";
    auto args = VirusScanner::arguments("--check {file}", file);
    require(args && args->size() == 2 && args->back().ends_with("a & b (1).pdf"),
            "single scanner argument");
    require(!VirusScanner::arguments("prefix{file}", file) &&
                !VirusScanner::arguments("{file} {file}", file),
            "invalid placeholder");
    ClipboardMonitor monitor;
    auto url = "https://example.org/A.ZIP?q=1";
    require(monitor.observe(std::string(" \t") + url + "\r\n", "pdf;zip").has_value() &&
                !monitor.observe(url, "zip"),
            "clipboard deduplication");
    require(extractLinks("<a href='https://example.org/a'>A</a> https://example.org/a").size() == 1,
            "unique links");
    JetBlockMapWidget map;
    map.update(kUnknownSize, {});
    require(map.buckets(1).empty(), "unknown map");
    Extent span{};
    span.end = kUnknownSize - 1;
    span.written = span.end / 2;
    span.state = ExtentState::Leased;
    map.update(span.end, std::span(&span, 1), 1);
    auto cells = map.buckets(99999);
    require(cells.size() == 4096 && cells.front() == ExtentState::Sealed &&
                cells.back() == ExtentState::Leased,
            "large map");
    std::set<std::string> icons{iconSvg("folder")};
    for (auto key : {"Downloading", "Pausing", "Retry wait", "Verifying", "Finalizing", "Unknown"})
        require(icons.insert(iconSvg(key)).second && !iconMask(key, 16).pixels.empty(), key);
}
void check(std::string_view scene, const agent::AuditReport &report) {
    if (report.passed && !report.incomplete && report.violations.empty())
        return;
    std::cerr << scene << " " << report.incompleteReason << "\n";
    for (auto &issue : report.violations)
        std::cerr << issue.semanticId << " " << issue.audit << " " << issue.message << " "
                  << issue.actual << " / " << issue.required << " " << issue.relatedSemanticId
                  << "\n";
    throw std::runtime_error("Workbench audit failed");
}
void audit(app::WindowSession &session, std::string_view scene, unsigned width = 1280,
           unsigned height = 820) {
    auto &root = session.root();
    auto &ctx = session.context();
    agent::AgentBridge bridge(root, ctx, width, height);
    require(bridge.settle(), "unstable frame");
    agent::AuditOptions options;
    options.strictSemanticIds = true;
    options.checkDuplicateSemanticIds = true;
    check(scene, bridge.auditPassive(options));
    check(scene, agent::runAudits(root, ctx, bridge.committedFrame(), options));
    agent::SweepConfig sweep;
    sweep.auditOptions = options;
    sweep.widths = {960, 1280, 1600};
    sweep.height = height;
    sweep.themes = {Theme::Daylight, Theme::Midnight};
    sweep.shrinkBreakingWidth = false;
    auto results = agent::runAuditSweep(root, ctx, sweep);
    for (auto &failure : results.failures)
        check(scene, failure.report);
    require(results.passed && !results.truncated && results.configsEvaluated == 6,
            "incomplete sweep");
}
template <class T> T &control(ui::Widget &root, std::string id) {
    auto widget = dynamic_cast<T *>(root.find(id));
    require(widget != nullptr, "missing " + id);
    return *widget;
}
void click(WorkbenchWindow &w, std::string id) {
    require(w.top(), "no dialog for " + id);
    control<ui::Button>(*w.top(), id).activate(w.ctx());
}
void checkLinks(WorkbenchWindow &w, MockDownloadEngine &engine, app::WindowSession &session) {
    std::string first = "https://example.org/a.zip";
    std::string second = "https://example.org/b.zip";
    w.input = first + "\n" + second + "\nhttps://example.org/book.pdf";
    w.dialog("links");
    auto &list = control<ui::TableView>(*w.top(), "links.list");
    auto &text = control<ui::LineEdit>(*w.top(), "links.html");
    control<ui::LineEdit>(*w.top(), "dialog.links.ext").setText(".ZIP");
    click(w, "links.all");
    require(list.rowCount() == 2 && list.isRowSelected(0) && list.isRowSelected(1) &&
                list.rowKey(0) == first,
            "select all filtered URLs");
    click(w, "links.none");
    require(!list.isRowSelected(0) && !list.isRowSelected(1), "unselect URLs");
    text.select(first.size() + 1, first.size() + 1 + second.size());
    click(w, "links.highlight");
    require(!list.isRowSelected(0) && list.isRowSelected(1), "mark highlighted URL");
    audit(session, "links");
    click(w, "dialog.links.apply");
    require(!w.top() && engine.batch.size() == 1 && engine.batch.front().url == second,
            "download highlighted URL");
    w.input = first + "\n" + second;
    w.dialog("links");
    click(w, "links.all");
    click(w, "dialog.links.apply");
    require(!w.top() && engine.batch.size() == 2 && engine.batch[0].url == first &&
                engine.batch[1].url == second,
            "download all URLs");
}
void auditDialogs(WorkbenchWindow &w, MockDownloadEngine &engine, app::WindowSession &session) {
    auto &transfer = control<ui::TabBar>(w, "transfer.tabs");
    for (std::size_t i = 1; i < 4; ++i) {
        transfer.select(i);
        require(transfer.currentIndex() == i, "transfer tab");
        audit(session, transfer.currentKey());
    }
    transfer.select(0);
    checkLinks(w, engine, session);
    for (std::string id :
         {"new",       "batch",   "options",        "rules",     "columns",        "properties",
          "defaults",  "toolbar", "createCategory", "category",  "removeCategory", "delete",
          "duplicate", "find",    "exportHtml",     "exportLog", "recent",         "shutdown",
          "exit",      "browser", "about",          "favorites"}) {
        if (id == "category" || id == "removeCategory")
            w.categories.invoke([](auto &tree) { tree.selectId("docs"); });
        w.dialog(id);
        require(w.top() && w.top()->semanticId == "dialog." + id, id);
        if (id == "createCategory")
            require(!control<ui::CheckBox>(*w.top(), "dialog.createCategory.sub").visible &&
                        !control<ui::CheckBox>(*w.top(), "dialog.createCategory.move").visible,
                    "unused category fields");
        if (id == "about") {
            require(control<ui::Label>(*w.top(), "about.license")
                            .accessibleName.find("GPL-3.0-only OR LicenseRef-Nuski-Commercial") !=
                        std::string::npos,
                    "license");
            require(
                control<ui::Label>(*w.top(), "about.unicode").accessibleName.find("Unicode-3.0") !=
                    std::string::npos,
                "Unicode notice");
        }
        audit(session, id);
        if (id == "options") {
            auto &bar = control<ui::TabBar>(*w.top(), "dialog.options.tabs");
            require(bar.tabCount() == 10, "options pages");
            for (std::size_t i = 1; i < bar.tabCount(); ++i) {
                bar.select(i);
                require(bar.currentIndex() == i, "options tab");
                audit(session, bar.currentKey());
            }
        }
        click(w, "dialog." + id + ".cancel");
        require(!w.top(), "modal dismissal " + id);
        w.categories.invoke([](auto &tree) { tree.selectId("all"); });
    }
}
void checkOptions(WorkbenchWindow &w, MockDownloadEngine &engine) {
    engine.sites = {{"Example.org", 2, false, {}}, {"example.org", 3, false, {}}};
    auto field = [&](std::string id) -> auto & {
        return control<ui::LineEdit>(*w.top(), "dialog.options." + id);
    };
    auto select = [&](std::string id) {
        control<ui::ComboBox>(*w.top(), "dialog.options." + id).select(1);
    };
    auto check = [&](std::string id) {
        control<ui::CheckBox>(*w.top(), "dialog.options." + id).setChecked(true);
    };
    w.dialog("options");
    field("site").setText("EXAMPLE.ORG");
    field("user").setText("user");
    field("password").setText("sample");
    field("proxy").setText("proxy.example.org");
    field("proxyUser").setText("proxy");
    field("proxyPassword").setText("sample");
    field("scanExt").setText("zip");
    field("openExt").setText("pdf");
    check("scan");
    field("program").setText((fs::current_path() / "shield.exe").string());
    field("args").setText("--check");
    click(w, "dialog.options.apply");
    require(w.top() && engine.stored.empty(), "invalid scanner arguments committed");
    field("args").setText("--check {file}");
    click(w, "dialog.options.apply");
    require(!w.top() && engine.sites.size() == 1 && engine.sites[0].host == "example.org" &&
                engine.profiles.size() == 1 && engine.accounts.size() == 1 &&
                engine.stored.size() == 2 && engine.profiles[0].credentialRef == engine.stored[0] &&
                engine.accounts[0].credentialRef == engine.stored[1] &&
                engine.settings_.virusScanExtensions == "zip" &&
                engine.settings_.autoOpenExtensions == "pdf",
            "profile creation and site deduplication");
    for (bool remove : {false, true}) {
        w.dialog("options");
        select("profile");
        select("siteChoice");
        select("loginChoice");
        require(field("proxyPassword").text().empty() && field("password").text().empty() &&
                    field("user").text() == (remove ? "changed" : "user"),
                "profile view");
        if (remove) {
            check("removeProxy");
            check("removeSite");
            check("removeLogin");
        } else {
            field("proxyTitle").setText("Test proxy");
            field("user").setText("changed");
            check("single");
        }
        click(w, "dialog.options.apply");
        require(!w.top(), "profile save");
        if (!remove)
            require(engine.profiles.at(0).title == "Test proxy" &&
                        engine.sites.at(0).oneConnectionPerFile && engine.stored.size() == 2,
                    "profile edit");
    }
    require(engine.profiles.empty() && engine.sites.empty() && engine.accounts.empty(),
            "profile removal");
}
void checkDrop(WorkbenchWindow &w) {
    auto session = w.app.session(w.dropZone());
    require(session, "drop session");
    auto &zone = control<DropZoneWindow>(session->root(), "drop.content");
    auto &ctx = session->context();
    using A = window::DragAction;
    for (std::string type : {"text/plain", "text/html", "text/uri-list"}) {
        std::string chosen;
        require(zone.onDragEnter({0, 0, {type}, A::Copy, nullptr, &chosen}, ctx) == A::Copy &&
                    chosen == type && zone.onDragMove({0, 0, {type}, A::Copy}, ctx) == A::Copy,
                "drag offer");
        std::string body = type == "text/html"
                               ? "<a href='https://example.org/a'>A</a> https://example.org/b"
                               : "https://example.org/item.zip";
        window::DragDropEvent drop;
        drop.allowedActions = A::Copy;
        drop.payload.entries.push_back({type, {body.begin(), body.end()}});
        require(zone.onDragDrop(drop, ctx) == A::Copy && w.top() &&
                    w.top()->semanticId == (type == "text/html" ? "dialog.links" : "dialog.new"),
                type);
        w.close(w.ctx());
    }
    require(zone.onDragMove({0, 0, {"image/png"}, A::Copy}, ctx) == A::None &&
                zone.onDragEnter({0, 0, {"text/plain"}, A::Move}, ctx) == A::None &&
                !zone.onFileDrop({0, 0, {"unsupported.bin"}}, ctx),
            "unsupported drag");
    Scratch scratch;
    for (auto name : {"links.lst", "links.html"}) {
        auto file = scratch.dir / name;
        std::ofstream(file) << "https://example.org/item.zip";
        auto path = file.u8string();
        require(zone.onFileDrop({0, 0, {std::string(path.begin(), path.end())}}, ctx), "file drop");
        for (int i = 0; i < 100 && !w.top(); ++i)
            w.app.loop().runOnce(20);
        require(w.top() && w.top()->semanticId == "dialog.new", "import dropped file");
        w.close(w.ctx());
    }
}
void checkNotices() {
    MockDownloadEngine engine;
    HeadlessEventLoop loop;
    app::Application app(loop);
    auto handle = WorkbenchWindow::create(app, engine, true);
    auto session = app.session(handle);
    require(session, "notice session");
    auto &w = static_cast<WorkbenchWindow &>(session->root());
    auto showing = [&](std::string id) {
        loop.runOnce();
        require(w.top() && w.top()->semanticId == "dialog." + id, "expected " + id);
    };
    w.dialog("new");
    auto &field = control<ui::LineEdit>(*w.top(), "dialog.new.url");
    field.setText("https://example.org/keep");
    using K = EngineNoticeKind;
    engine.notice({K::DuplicateUrl, "id34", {}, {}});
    engine.notice({K::ShutdownCountdown, {}, {}, {}});
    engine.notice({K::ExitCountdown, {}, {}, {}});
    showing("new");
    require(field.text() == "https://example.org/keep", "modal input lost");
    w.close(w.ctx());
    showing("duplicate");
    click(w, "dialog.duplicate.apply");
    require(engine.repeated == std::vector<JobId>{"id34"}, "queued duplicate job ID");
    showing("shutdown");
    w.push(std::make_unique<ui::PopupMenu>(), w.ctx());
    loop.advance(std::chrono::seconds(31));
    loop.runOnce();
    require(w.close(w.ctx()), "close covering overlay");
    showing("shutdown");
    loop.advance(std::chrono::seconds(31));
    loop.runOnce();
    showing("exit");
    w.close(w.ctx());
    app.close(handle);
    loop.runOnce();
}
void checkLayout() {
    Scratch scratch;
    auto file = scratch.dir / "layout.json";
    MockDownloadEngine engine;
    EventLoop loop;
    app::Application app(loop);
    for (int pass = 0; pass < 3; ++pass) {
        if (pass == 2)
            std::ofstream(file) << "{invalid";
        auto handle = WorkbenchWindow::create(app, engine, true, file);
        auto session = app.session(handle);
        require(session, "layout session");
        auto &w = static_cast<WorkbenchWindow &>(session->root());
        auto &list = control<ui::TableView>(w, "queue.jobs");
        require(w.dock->panelCount() == 4 &&
                    list.columns().at(2).width == (pass == 1 ? 302.f : 210.f),
                "layout persistence or corrupt fallback");
        if (pass == 0) {
            auto columns = list.saveColumnState();
            columns.at(2).width = 302;
            list.restoreColumnState(columns);
            w.dock->setActivePanel("site");
            w.saveLayout();
            require(fs::is_regular_file(file), "layout not saved");
        } else if (pass == 1) {
            require(w.dock->activePanelId() == "site", "dock layout restore");
            for (std::string id : {"site", "queue", "categories", "transfer"}) {
                auto &dock = *w.dock;
                require(dock.setActivePanel(id), id);
                agent::AgentBridge bridge(w, w.ctx(), 1280, 820);
                require(bridge.settle(), "settle before drag");
                auto tab = dock.tabBoundsForPanel(id);
                auto title = dock.panelInfo(id).value().title;
                require(!tab.empty() && title != id &&
                            dock.onPointer({tab.x + 5, tab.y + 5, window::MouseButton::Left, true},
                                           w.ctx()) &&
                            dock.onMove({-50, -50}, w.ctx()) &&
                            dock.onPointer({-50, -50, window::MouseButton::Left, false}, w.ctx()),
                        "tear off " + id);
                auto floating = w.floatingWindow(id);
                auto window = app.session(floating);
                require(window && !dock.hasPanel(id), "floating " + id);
                engine.settings_.compactDesktop = !engine.settings_.compactDesktop;
                w.applySettings();
                require(window->context().compactDesktop() == w.ctx().compactDesktop() &&
                            window->context().style.density == w.ctx().style.density,
                        "floating density");
                agent::AgentBridge floatingBridge(window->root(), window->context(), 820, 600);
                require(floatingBridge.settle(), "settle floating panel");
                if (id == "site")
                    control<ui::Button>(window->root(), "site.favorites")
                        .activate(window->context());
                if (id == "queue")
                    list.rowContextMenuRequested.emit(0, 5, 5);
                if (id == "categories")
                    control<CategoryTreePanel>(window->root(), "categories")
                        .contextMenuRequested.emit("docs", 5, 5);
                if (id != "transfer")
                    require(!w.top() && static_cast<ui::OverlayStack &>(window->root()).top(),
                            "popup owner " + id);
                require(app.close(floating), "close floating window");
                loop.runOnce();
                require(dock.isPanelDocked(id) && dock.panelInfo(id).value().title == title,
                        "redock " + id);
            }
        }
        app.close(handle);
        loop.runOnce();
    }
}
void run() {
    MockDownloadEngine engine;
    EventLoop loop;
    app::Application app(loop);
    auto handle = WorkbenchWindow::create(app, engine, true);
    auto session = app.session(handle);
    require(session, app.lastError());
    auto &host = static_cast<WorkbenchWindow &>(session->root());
    require(host.current() && host.current()->record.id == "id0", "initial selection");
    auto *list = dynamic_cast<ui::TableView *>(host.find("queue.jobs"));
    require(list && list->rowCount() == 520 && list->columns().size() == 15, "virtual model");
    auto updated = std::make_shared<WorkbenchSnapshot>(*engine.data);
    updated->revision = 1;
    updated->jobs[0].percent = 55;
    engine.publish(updated);
    loop.runOnce();
    require(list->semanticCellText(0, 5, true) == "55%", "incremental progress");
    list->selectionModel().toggleKey("id1");
    list->setSort(2, ui::SortOrder::Descending);
    require(list->rowKey(0) == "id99" && list->selectedRow() > 400 && host.current() &&
                host.current()->record.id == "id1" && host.selection().size() == 2,
            "sort must reorder rows and preserve off-screen focus");
    require(host.snapshot->jobs.front().record.id == "id0", "sort mutated queue");
    auto &chart = control<canvas::ChartView>(host, "transfer.speed");
    chart.arrange({0, 0, 600, 180});
    auto plot = chart.plotBounds();
    chart.onMove({plot.x + 1, plot.bottom() - 1}, host.ctx());
    require(chart.hover() && chart.hover()->sample.y == 200.,
            "empty job history showed global data");
    list->setSort(2, ui::SortOrder::None);
    auto reordered = std::make_shared<WorkbenchSnapshot>(*updated);
    reordered->revision = 2;
    std::swap(reordered->jobs[1].record.queueOrder, reordered->jobs[500].record.queueOrder);
    host.refresh(reordered);
    require(list->selectedRow() == 500 && list->isRowSelected(0) && list->isRowSelected(500),
            "snapshot reorder lost multi-selection");
    list->selectRow(0);
    for (bool compact : {false, true}) {
        engine.settings_.compactDesktop = compact;
        host.applySettings();
        host.actions.trigger("downloads");
        audit(*session, "downloads");
        auditDialogs(host, engine, *session);
        host.actions.trigger("site");
        audit(*session, "site");
        host.showDropZone();
        auto zone = app.session(host.dropZone());
        require(zone, "drop zone");
        require(zone->context().compactDesktop() == compact &&
                    zone->context().style.density == host.ctx().style.density,
                "drop density");
        audit(*zone, "drop", 248, 104);
    }
    host.actions.trigger("downloads");
    host.input = "https://example.org/library.pdf";
    host.dialog("new");
    auto *submit = dynamic_cast<ui::Button *>(host.top()->find("dialog.new.apply"));
    require(submit, "new download submit");
    submit->activate(host.ctx());
    require(engine.added.size() == 1 && engine.added[0].url == "https://example.org/library.pdf" &&
                !host.top(),
            "new download request");
    host.dialog("batch");
    auto *pattern = dynamic_cast<ui::LineEdit *>(host.top()->find("dialog.batch.pattern"));
    auto *preview = dynamic_cast<ui::TableView *>(host.top()->find("dialog.batch.preview"));
    require(pattern && preview, "batch controls");
    pattern->setText("https://example.org/file-(*).zip");
    require(preview->rowCount() == 10, "live preview");
    host.close(host.ctx());
    host.explorer.invoke([&](auto &panel) {
        panel.visit(host, "https://example.org/old/", "");
        auto old = engine.browse;
        panel.visit(host, "https://example.org/new/", "");
        SiteBrowseResult result;
        result.resolvedUrl = "https://example.org/new/";
        result.entries.push_back({"item", "https://example.org/new/item", false, 32, 0, ""});
        engine.browse(result);
        old({});
    });
    loop.runOnce();
    auto files = dynamic_cast<ui::TableView *>(host.find("site.files"));
    require(files && files->rowCount() == 1, "late browse result replaced current folder");
    host.actions.trigger("site");
    files->selectRow(0);
    engine.settings_.lastCategoryId = "docs";
    control<ui::Button>(host, "site.getFiles").activate(host.ctx());
    require(engine.batch.size() == 1 && engine.batch.front().categoryId == "docs", "site category");
    checkOptions(host, engine);
    checkDrop(host);
    host.dialog("category");
    require(!host.top(), "All has no editable category");
    host.dialog("exit");
    auto stale = engine.publish;
    app.close(handle);
    loop.runOnce();
    stale(updated);
    loop.runOnce();
    require(!engine.publish && !engine.notice, "engine callback teardown");
}
} // namespace
int main() {
    try {
        boundaries();
        checkNotices();
        checkLayout();
        run();
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
