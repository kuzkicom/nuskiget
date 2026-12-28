// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "workbench_window.h"
#include "appearance.h"
#include "controls.h"
#include "core/pathsafe.h"
#include "core/redacting_log.h"
#include "drop_zone_window.h"
#include "icons.h"
#include "panels.h"
#include "platform/safe_open_and_scanner.h"
#include <cmath>
#include <fstream>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#include <nuski/core/fs.h>
#include <nuski/desktop/open_external.h>
#include <nuski/devtools/inspector.h>
namespace fractureget {
using namespace controls;
namespace fs = std::filesystem;
using Json = core::JsonValue;
namespace {
fs::path executableDir() {
#ifdef _WIN32
    std::wstring buffer(32768, L'\0');
    const auto n = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (n && n < buffer.size())
        return fs::path(buffer.substr(0, n)).parent_path();
#elif defined(__APPLE__)
    std::uint32_t size{};
    _NSGetExecutablePath(nullptr, &size);
    std::string path(size, '\0');
    if (size && _NSGetExecutablePath(path.data(), &size) == 0)
        return fs::path(path.c_str()).parent_path();
#elif defined(__linux__)
    std::error_code ec;
    auto path = fs::read_symlink("/proc/self/exe", ec);
    if (!ec)
        return path.parent_path();
#endif
    return {};
}
bool includesExtension(const std::string &name, const std::string &extensions) {
    const auto dot = name.rfind('.');
    if (dot == name.npos || dot + 1 == name.size())
        return false;
    const auto ext = lower(name.substr(dot + 1));
    if (ext.empty() || ext.find(';') != ext.npos)
        return false;
    std::size_t pos = 0;
    while (pos <= extensions.size()) {
        auto end = extensions.find(';', pos);
        if (end == extensions.npos)
            end = extensions.size();
        auto token = extensions.substr(pos, end - pos);
        while (!token.empty() && std::isspace(static_cast<unsigned char>(token.front())))
            token.erase(token.begin());
        while (!token.empty() && std::isspace(static_cast<unsigned char>(token.back())))
            token.pop_back();
        if (!token.empty() && token.front() == '.')
            token.erase(token.begin());
        if (!token.empty() && lower(token) == ext)
            return true;
        if (end == extensions.size())
            break;
        pos = end + 1;
    }
    return false;
}
// Notifications are transient overlays. Leave the bandwidth and connection
// controls available even while several downloads complete together.
class WorkbenchToasts final : public ToastHost {
    StatusBar &status_;

  public:
    explicit WorkbenchToasts(StatusBar &bar) : status_(bar) {}
    void arrange(RectF box) override {
        box.height = std::max(0.f, box.height - status_.bounds.height);
        ToastHost::arrange(box);
    }
};
constexpr const char *panelIds[]{"categories", "queue", "transfer", "site"};
constexpr const char *toolbarIds[]{"new",    "batch",      "start", "pause",
                                   "delete", "properties", "site",  "options"};
} // namespace
WorkbenchWindow::WorkbenchWindow(app::Application &application, IDownloadEngine &source,
                                 bool testing, fs::path layout)
    : layout_(std::move(layout)), app(application), engine(source), headless(testing) {
    semanticId = "workbench";
    accessibleName = "FractureGet";
    auto &frame = child<FlexBox>(*this, "frame", Direction::Column);
    auto &menu = child<MenuBar>(frame, "main.menu", &actions);
    menu.flexShrink = 0;
    registerActions(menu);
    toolbar_ = &child<ToolBar>(frame, "main.toolbar", &actions);
    toolbar_->flexShrink = 0;
    for (auto id : toolbarIds)
        toolbar_->addAction(id);
    dock = &child<dock::DockWorkspace>(frame, "workspace");
    dock->flexGrow = 1;
    dock->role = SemanticRole::TabList;
    dock->accessibleName = "Workspace tabs";
    status_ = &child<StatusBar>(frame, "main.status");
    status_->flexShrink = 0;
    auto &mode = child<ComboBox>(*status_, "main.speedMode",
                                 std::vector<std::string>{"Unlimited", "Manual", "Automatic"},
                                 static_cast<std::size_t>(engine.settings().speedLimitMode));
    mode.accessibleName = "Speed";
    mode.tooltip = "Global bandwidth limit";
    mode.minSize.width = 150;
    mode.flexShrink = 0;
    listen(*this, mode.changed, [](auto &host, std::size_t value) {
        auto next = static_cast<SpeedLimitMode>(value);
        if (host.engine.settings().speedLimitMode != next)
            host.engine.setSpeedMode(next);
    });
    button(*status_, "main.speedSettings", "Limits", [this] { dialog("limits"); });
    auto &less = button(*status_, "main.minus", "−", [this] { actions.trigger("fewer"); });
    less.tooltip = "Decrease connections for selected downloads";
    auto &more = button(*status_, "main.plus", "+", [this] { actions.trigger("more"); });
    more.tooltip = "Increase connections for selected downloads";
    toast_ = &child<WorkbenchToasts>(*this, "main.toasts", *status_);
    child<devtools::DevToolsInspector>(*this, "main.devtools");
    auto install = [&]<class T>(WeakRef<T> &ref, std::string id, std::string title) {
        auto panel = std::make_unique<T>(*this);
        panel->accessibleName = title;
        ref = WeakRef(*panel);
        if (id == "categories")
            dock->addPanel(id, title, std::move(panel), {}, dock::DockZone::Center, false);
        else if (id == "site")
            dock->addPanel(id, title, std::move(panel), "queue", dock::DockZone::Center, false);
        else
            dock->registerPanel(id, title, std::move(panel), false);
    };
    install(categories, "categories", "Categories");
    install(queue, "queue", "Downloads");
    dock->splitPanel("categories", "queue", Direction::Row, .24f);
    install(inspector, "transfer", "Transfer");
    dock->splitPanel("queue", "transfer", Direction::Column, .53f);
    install(explorer, "site", "Site Explorer");
    dock->setActivePanel("queue");
    dock->setOnTearOff([weak = WeakRef(*this)](std::string id, std::unique_ptr<Widget> panel) {
        weak.invoke([&](auto &host) { host.tearOff(std::move(id), std::move(panel)); });
    });
    identify(*this);
}
WorkbenchWindow::Handle WorkbenchWindow::create(app::Application &app, IDownloadEngine &engine,
                                                bool headless, fs::path layout) {
    if (!headless && layout.empty())
        layout = core::StandardPaths::configDir() / "FractureGet" / "workspace.json";
    auto root = std::make_unique<WorkbenchWindow>(app, engine, headless, std::move(layout));
    auto config = app::defaultWindowConfig();
    config.title = "FractureGet";
    config.appId = "com.fractureget.host";
    config.width = 1280;
    config.height = 820;
    config.minWidth = 960;
    config.minHeight = 680;
    auto handle = headless ? app.createHeadless(std::move(root), config)
                           : app.createWindow(std::move(root), config);
    if (auto session = app.session(handle))
        static_cast<WorkbenchWindow &>(session->root()).attach(handle);
    return handle;
}
UiContext &WorkbenchWindow::ctx() const {
    return *context_;
}
void WorkbenchWindow::attach(Handle handle) {
    main_ = handle;
    auto session = app.session(main_);
    context_ = &session->context();
    if (!headless)
        systemTheme_ = window::querySystemTheme();
    auto weak = WeakRef(*this);
    session->onThemeChanged = [weak](const ThemeTokens &detected) {
        weak.invoke([&](WorkbenchWindow &host) {
            auto info = systemThemeInfoFromTokens(detected);
            if (!host.headless) {
                auto current = window::querySystemTheme();
                // A portal query can lag behind the notification. Keep the
                // event's entire palette when the polarities disagree.
                if (current.dark == info.dark)
                    info = std::move(current);
            }
            host.systemTheme_ = std::move(info);
            if (host.appearancePreview_)
                host.applyAppearance(*host.appearancePreview_, true);
            else
                host.applySettings();
        });
    };
    auto post = app.loop().poster();
    actions.bindShortcuts(ctx(), *this);
    auto &dev = static_cast<devtools::DevToolsInspector &>(*find("main.devtools"));
    dev.bindShortcut(ctx());
    session->onFrame = [ref = WeakRef(dev), context = WeakRef(ctx())](auto &report) {
        ref.invoke([&](auto &tools) {
            tools.recordFrameSample(
                {0, report.renderUs, report.presentUs,
                 static_cast<std::uint32_t>(std::min<std::size_t>(UINT32_MAX, report.primitives)),
                 0, 0});
            if (tools.isOpen())
                context.invoke([&](auto &c) { tools.setSnapshot(c.semanticSnapshot()); });
        });
    };
    if (!headless) {
        notifications_ = std::make_unique<NotificationHelper>(app.loop(), *toast_);
        tray_ = std::make_unique<TrayAdapter>(app.loop(), *this, [weak](std::string id) {
            weak.invoke([&](auto &w) {
                if (id == "new")
                    w.raise();
                w.actions.trigger(id);
            });
        });
        session->onCloseRequested = [weak] {
            bool close = true;
            weak.invoke([&](auto &w) {
                if (auto s = w.app.session(w.main_);
                    s && w.engine.settings().minimizeOnClose && w.tray_->hide(*s))
                    close = false;
            });
            return close;
        };
    }
    session->onClosing = [weak] {
        weak.invoke([](auto &host) {
            host.saveLayout();
            auto floating = std::move(host.floating_);
            host.detachLifetime();
            for (auto &[id, h] : floating)
                host.app.close(h);
            if (host.drop_)
                host.app.close(host.drop_);
        });
    };
    loadLayout();
    applySettings();
    refresh(engine.snapshot());
    engine.setSnapshotCallback([weak, post](auto snapshot) {
        post.post(weak, [snapshot](auto &w) { w.refresh(snapshot); });
    });
    engine.setNoticeCallback([weak, post](const EngineNotice &event) {
        post.post(weak, [event](auto &w) { w.notice(event); });
    });
    tick_ = app.loop().addTimer(250, true, [weak] { weak.invoke([](auto &w) { w.onTick(); }); });
    if (engine.settings().showDropZone)
        showDropZone();
}
ThreadPool &WorkbenchWindow::fileWorkers() {
    if (!files_)
        files_ = std::make_unique<ThreadPool>(2);
    return *files_;
}
WorkbenchWindow::~WorkbenchWindow() {
    detachLifetime();
    if (tick_)
        app.loop().cancelTimer(tick_);
    if (context_) {
        engine.setNoticeCallback({});
        engine.setSnapshotCallback({});
    }
    // In headless/test mode join synchronously for deterministic teardown under sanitizers.
    // In interactive mode detach only if a background pool may still be blocked on an OS dialog.
    if (headless) {
        files_.reset();
        scans_.reset();
    } else if (files_ || scans_) {
        try {
            std::thread([files = std::move(files_), scans = std::move(scans_)]() mutable {
                files.reset();
                scans.reset();
            }).detach();
        } catch (const std::system_error &) {
            // Thread creation failed. The closure drains both pools inline.
        }
    }
}
void WorkbenchWindow::tearOff(std::string id, std::unique_ptr<Widget> panel) {
    auto root = std::make_unique<OverlayStack>();
    root->semanticId = "floating." + id;
    auto cfg = app::defaultWindowConfig();
    cfg.title = panel->accessibleName.empty() ? id : panel->accessibleName;
    cfg.width = 820;
    auto handle = headless ? app.createHeadless(std::move(root), cfg)
                           : app.createWindow(std::move(root), cfg);
    auto session = app.session(handle);
    if (!session) {
        dock->addPanel(id, cfg.title, std::move(panel), {}, dock::DockZone::Center, false);
        return;
    }
    floating_[id] = handle;
    panel->visible = true;
    auto &content = session->root().add(std::move(panel));
    styleSession(*session);
    session->onClosing = [weak = WeakRef(*this), id, title = cfg.title, ref = WeakRef(content)] {
        weak.invoke([&](WorkbenchWindow &host) {
            host.floating_.erase(id);
            ref.invoke([&](Widget &item) {
                if (auto parent = item.parent()) {
                    auto owned = parent->take(item);
                    if (owned)
                        host.dock->addPanel(id, title, std::move(owned), host.dock->activePanelId(),
                                            dock::DockZone::Center, false);
                    host.requestFrame();
                }
            });
        });
    };
    session->requestFrame();
}
void WorkbenchWindow::saveLayout() {
    if (layout_.empty() || !floating_.empty())
        return;
    Json::Array columns;
    queue.invoke([&](auto &q) {
        for (auto &c : q.list.saveColumnState())
            columns.emplace_back(
                Json::Object{{"key", c.key}, {"width", c.width}, {"visible", c.visible}});
    });
    Json::Array tools;
    for (auto &item : toolbar_->children())
        if (item->visible)
            tools.emplace_back(std::string(item->semanticId));
    Json data = Json::Object{
        {"version", 1}, {"dock", dock->saveLayoutJson()}, {"columns", columns}, {"toolbar", tools}};
    std::error_code ec;
    if (layout_.has_parent_path())
        fs::create_directories(layout_.parent_path(), ec);
    if (ec || !core::AtomicFile::write(layout_, data.serialize()))
        notify("Could not save the layout");
}
void WorkbenchWindow::loadLayout() {
    std::error_code ec;
    if (layout_.empty() || !fs::is_regular_file(layout_, ec))
        return;
    auto size = fs::file_size(layout_, ec);
    if (ec || size > 1024 * 1024)
        return;
    std::string bytes(static_cast<std::size_t>(size), '\0');
    std::ifstream in(layout_, std::ios::binary);
    if (!in.read(bytes.data(), static_cast<std::streamsize>(size)))
        return;
    auto data = Json::parse(bytes, core::JsonParseOptions{true, 48});
    auto obj = data ? data->getIf<Json::Object>() : nullptr;
    if (!obj || (*obj)["version"] != Json(1))
        return;
    auto fallback = dock->saveLayoutJson();
    if (!dock->restoreLayoutJson((*obj)["dock"]) ||
        !std::all_of(std::begin(panelIds), std::end(panelIds),
                     [&](auto id) { return dock->isPanelDocked(id); }))
        dock->restoreLayoutJson(fallback);
    if (auto cols = (*obj)["columns"].getIf<Json::Array>(); cols && cols->size() == 15) {
        std::vector<ColumnState> state;
        for (auto &val : *cols) {
            auto o = val.getIf<Json::Object>();
            if (!o)
                return;
            auto key = (*o)["key"].getIf<std::string>();
            auto colVisible = (*o)["visible"].getIf<bool>();
            auto d = (*o)["width"].getIf<double>();
            auto i = (*o)["width"].getIf<std::int64_t>();
            double width = d ? *d : i ? double(*i) : 0;
            if (!key || !colVisible || !(width >= 60 && width <= 4096))
                return;
            state.push_back({*key, float(width), *colVisible});
        }
        if (std::any_of(state.begin(), state.end(), [](auto &c) { return c.visible; }))
            queue.invoke([&](auto &q) { q.list.restoreColumnState(state); });
    }
    if (auto tools = (*obj)["toolbar"].getIf<Json::Array>(); tools && !tools->empty()) {
        auto saved = [&](const auto &item) {
            return std::find(tools->begin(), tools->end(), Json(std::string(item->semanticId))) !=
                   tools->end();
        };
        if (std::any_of(toolbar_->children().begin(), toolbar_->children().end(), saved))
            for (auto &item : toolbar_->children())
                item->visible = saved(item);
    }
}
void WorkbenchWindow::styleSession(app::WindowSession &session) const {
    // Nuski dispatches native theme changes to each window independently.
    if (!session.onThemeChanged)
        if (auto mainSession = app.session(main_))
            session.onThemeChanged = mainSession->onThemeChanged;
    auto &target = session.context();
    target.followSystemTheme = ctx().followSystemTheme;
    target.setTheme(ctx().theme);
    target.setCompactDesktop(ctx().compactDesktop());
    target.setThemeStyle(ctx().style);
    session.requestFrame();
}
AppSettings WorkbenchWindow::appearanceSettings() const {
    return appearancePreview_ ? *appearancePreview_ : engine.settings();
}
void WorkbenchWindow::applyAppearance(const AppSettings &s, bool preview) {
    if (preview)
        appearancePreview_ = s;
    else
        appearancePreview_.reset();
    if (!headless && !ctx().followSystemTheme && s.themeMode == "system")
        systemTheme_ = window::querySystemTheme();
    ctx().followSystemTheme = s.themeMode == "system";
    ctx().setTheme(resolveThemeTokens(s, systemTheme_));
    ctx().setCompactDesktop(s.compactDesktop);
    ctx().setThemeStyle(resolveThemeStyle(s));
    for (auto &b : toolbar_->children())
        if (auto tool = dynamic_cast<ToolButton *>(b.get()))
            tool->showTextBesideIcon = s.showToolbarText;
    queue.invoke([&](auto &panel) { panel.refresh(*this); });
    if (auto zone = app.session(drop_))
        styleSession(*zone);
    for (auto &[key, h] : floating_)
        if (auto panel = app.session(h))
            styleSession(*panel);
    updateInspector();
    requestFrame();
}
void WorkbenchWindow::applySettings() {
    applyAppearance(engine.settings(), false);
}
void WorkbenchWindow::setSystemThemeForTesting(const window::SystemThemeInfo &info) {
    systemTheme_ = info;
}
void WorkbenchWindow::refresh(std::shared_ptr<const WorkbenchSnapshot> data) {
    if (!data || (snapshot && data->revision < snapshot->revision))
        return;
    snapshot = std::move(data);
    categories.invoke([&](auto &p) { p.refresh(*snapshot); });
    queue.invoke([&](auto &p) { p.refresh(*this); });
    updateInspector();
    auto speed = std::to_string(snapshot->totalSpeedBps / 1024) + " KiB/s";
    status_->setSegment("active", std::to_string(snapshot->activeJobCount) + " active");
    status_->setSegment("waiting", std::to_string(snapshot->queuedJobCount) + " queued");
    status_->setSegment("speed", speed, true);
    auto &mode = static_cast<ComboBox &>(*status_->find("main.speedMode"));
    const auto selectedMode = static_cast<std::size_t>(snapshot->speedMode);
    if (selectedMode <= 2 && selectedMode != mode.currentIndex())
        mode.select(selectedMode);
    auto limit = snapshot->effectiveLimitBps;
    if (!snapshot->schedulerActive && !limit)
        status_->removeSegment("limit");
    else
        status_->setSegment(
            "limit",
            (snapshot->schedulerActive ? std::string("Scheduled  ") : std::string{}) +
                (limit ? std::to_string(limit / 1024) + " KiB/s cap" : ""),
            true);
    if (auto s = app.session(drop_))
        if (auto zone = dynamic_cast<DropZoneWindow *>(s->root().find("drop.content")))
            zone->refresh(snapshot);
    requestFrame();
}
void WorkbenchWindow::onTick() {
    presentPending();
    inspector.invoke([&](auto &p) { p.sample(*this); });
    if (!tray_ || !ctx().window)
        return;
    if (snapshot)
        tray_->update("FractureGet  " + std::to_string(snapshot->totalSpeedBps / 1024) + " KiB/s");
    auto settings = engine.settings();
    if (settings.monitorClipboard && !top())
        if (auto url = clipboard_.poll(*ctx().window, settings.monitoredExtensions)) {
            input = *url;
            raise();
            dialog("new");
        }
}
void WorkbenchWindow::updateInspector() {
    inspector.invoke([&](auto &p) { p.refresh(*this); });
}
std::vector<JobId> WorkbenchWindow::selection() const {
    std::vector<JobId> ids;
    queue.invoke([&](auto &p) { ids = p.selection(); });
    return ids;
}
const JobRowView *WorkbenchWindow::current() const {
    const JobRowView *j = nullptr;
    queue.invoke([&](auto &q) { j = q.item(q.list.selectedRow()); });
    return j;
}
void WorkbenchWindow::raise() {
    if (auto s = app.session(main_)) {
        s->show();
        if (ctx().window)
            ctx().window->activate();
    }
}
void WorkbenchWindow::notify(std::string message) {
    toast_->show("FractureGet", redactLog(message));
}
bool WorkbenchWindow::modalOpen() const {
    // A transient menu may cover a modal, so checking top() alone is insufficient.
    return std::any_of(children().begin(), children().end(), [](const auto &child) {
        return child->visible && dynamic_cast<ModalDialog *>(child.get());
    });
}
void WorkbenchWindow::presentPending() {
    if (pending_.empty() || modalOpen())
        return;
    auto notice = std::move(pending_.front());
    pending_.pop_front();
    using K = EngineNoticeKind;
    raise();
    openDialog(notice.kind == K::DuplicateUrl        ? "duplicate"
               : notice.kind == K::ShutdownCountdown ? "shutdown"
                                                     : "exit",
               std::move(notice.jobId));
}
void WorkbenchWindow::notice(const EngineNotice &e) {
    auto s = engine.settings();
    using K = EngineNoticeKind;
    if (!headless && e.kind == K::JobCompleted && (s.virusScanEnabled || s.autoOpenCompleted))
        completed(e.jobId, s);
    if (e.kind == K::DuplicateUrl || e.kind == K::ShutdownCountdown || e.kind == K::ExitCountdown) {
        pending_.push_back(e);
        presentPending();
        return;
    }
    auto sound = e.kind == K::JobCompleted   ? "done.wav"
                 : e.kind == K::JobFailed    ? "error.wav"
                 : e.kind == K::AllCompleted ? "all_done.wav"
                 : e.kind == K::JobAdded     ? "added.wav"
                                             : nullptr;
    if (sound && s.enableSounds && !headless) {
        auto asset = fs::path("assets") / "audio" / sound;
        auto dir = executableDir();
        if (dir.empty() || !NotificationHelper::play(dir / asset))
            NotificationHelper::play(asset);
    }
    if (notifications_ && s.showCompletionNotification && sound)
        notifications_->show(redactLog(e.title), redactLog(e.body));
    else
        toast_->show(redactLog(e.title), redactLog(e.body));
}
void WorkbenchWindow::completed(const JobId &id, const AppSettings &settings) {
    auto latest = engine.snapshot();
    if (!latest)
        return;
    auto it = std::find_if(latest->jobs.begin(), latest->jobs.end(),
                           [&](auto &j) { return j.record.id == id; });
    if (it == latest->jobs.end() || it->record.status != JobStatus::Completed)
        return;
    const auto &record = it->record;
    bool scan = settings.virusScanEnabled &&
                includesExtension(record.fileName, settings.virusScanExtensions);
    bool open = settings.autoOpenCompleted &&
                includesExtension(record.fileName, settings.autoOpenExtensions) &&
                SafeOpen::allowsAutoOpen(fromUtf8(record.fileName));
    if (!scan && !open)
        return;
    auto folder = fromUtf8(record.saveDir);
    if (!folder.is_absolute())
        return;
    auto file = safeJoinPath(folder, record.fileName);
    if (!file)
        return;
    if (!scan) {
        if (!SafeOpen::open(file.value(), true, notifications_ ? notifications_->bus() : nullptr))
            notify("Could not open the download");
        return;
    }
    // A failed or cancelled scan must never fall through to automatic opening.
    try {
        if (!scans_)
            scans_ = std::make_unique<ThreadPool>(1);
        (void)scans_->submitTo(
            app.loop(), WeakRef(*this),
            [program = fromUtf8(settings.virusScannerPath), args = settings.virusScannerArgs,
             path = file.value(), owner = WeakRef(*this)] {
                return owner.alive() && VirusScanner::scan(program, args, path);
            },
            [id, open, path = file.value(), name = record.fileName,
             dir = record.saveDir](WorkbenchWindow &host, bool clean) {
                if (!clean) {
                    host.notify("Virus scan failed or reported a threat");
                    return;
                }
                auto data = host.engine.snapshot();
                auto prefs = host.engine.settings();
                if (!open || !data || !prefs.autoOpenCompleted ||
                    !includesExtension(name, prefs.autoOpenExtensions))
                    return;
                for (const auto &row : data->jobs) {
                    const auto &job = row.record;
                    if (job.id == id && job.status == JobStatus::Completed &&
                        job.fileName == name && job.saveDir == dir) {
                        if (!SafeOpen::open(path, true,
                                            host.notifications_ ? host.notifications_->bus()
                                                                : nullptr))
                            host.notify("Could not open the scanned download");
                        return;
                    }
                }
            });
    } catch (const std::length_error &) {
        notify("Scanner queue full. Download left unopened");
    }
}
void WorkbenchWindow::showDropZone() {
    if (auto s = app.session(drop_))
        s->show();
    else
        drop_ = DropZoneWindow::create(*this);
}
void WorkbenchWindow::openJob(bool folder) {
    auto j = current();
    if (!j)
        return;
    auto path = fromUtf8(j->record.saveDir);
    if (!path.is_absolute())
        return;
    if (folder) {
        std::error_code ec;
        if (!fs::is_directory(fs::symlink_status(path, ec)) || ec) {
            notify("Unable to open folder");
            return;
        }
        desktop::openExternal(j->record.saveDir);
        return;
    }
    auto target = safeJoinPath(path, j->record.fileName);
    if (j->record.status != JobStatus::Completed || !target ||
        !SafeOpen::open(target.value(), false, notifications_ ? notifications_->bus() : nullptr))
        notify("Unable to open this download");
}
void WorkbenchWindow::activate(const JobRowView &j) {
    auto s = engine.settings();
    auto status = j.record.status;
    auto action = status == JobStatus::Completed ? s.dblClickCompleted
                  : status == JobStatus::Error   ? s.dblClickFailed
                                                 : s.dblClickDownloading;
    if (action == DoubleClickAction::OpenFile || action == DoubleClickAction::OpenFolder)
        openJob(action == DoubleClickAction::OpenFolder);
    else if (action == DoubleClickAction::StartPause)
        actions.trigger(status == JobStatus::Downloading ? "pause" : "start");
    else
        dialog("properties");
}
void WorkbenchWindow::registerActions(MenuBar &menu) {
    auto add = [&](std::string id, std::string title, Key key = Key::Unknown,
                   std::function<void()> fn = {}) {
        Action a;
        a.id = id;
        a.label = title;
        a.iconSvg = iconSvg(id);
        a.key = key;
        if (key != Key::Unknown) {
#ifdef __APPLE__
            a.mods = window::ModSuper;
            a.shortcutHint = "Cmd+";
#else
            a.mods = window::ModCtrl;
            a.shortcutHint = "Ctrl+";
#endif
            a.shortcutHint += char('A' + int(key) - int(Key::A));
        }
        a.trigger = [weak = WeakRef(*this), fn, id] {
            weak.invoke([&](auto &host) {
                if (fn)
                    fn();
                else
                    host.dialog(id);
            });
        };
        actions.registerAction(std::move(a));
    };
    add("new", "New download", Key::N);
    add("batch", "Batch download", Key::B);
    add("links", "Grab links");
    add("defaults", "Download defaults");
    add("limits", "Bandwidth profiles");
    add("data", "Import and backup");
    add("collections", "Collections");
    add("library", "Download library");
    add("more", "Increase connections", Key::Unknown,
        [this] { engine.increaseSplits(selection()); });
    add("fewer", "Decrease connections", Key::Unknown,
        [this] { engine.decreaseSplits(selection()); });
    add("again", "Restart download");
    add("checkUpdate", "Check for updates", Key::Unknown,
        [this] { engine.checkForUpdate(selection()); });
    add("retryFailed", "Retry failed downloads", Key::Unknown, [this] {
        std::vector<JobId> ids;
        if (snapshot)
            for (auto &row : snapshot->jobs)
                if (row.record.status == JobStatus::Error)
                    ids.push_back(row.record.id);
        if (ids.empty())
            notify("No failed downloads");
        else
            engine.startJobs(ids);
    });
    add("properties", "Properties", Key::P);
    add("find", "Find", Key::F);
    add("options", "Options", Key::O);
    add("rules", "Download rules");
    add("columns", "Columns");
    add("toolbar", "Customize toolbar");
    add("createCategory", "New category");
    add("category", "Category properties");
    add("removeCategory", "Delete category");
    add("recent", "Recent downloads");
    add("exportHtml", "Export HTML");
    add("exportLog", "Export log");
    add("browser", "Browser integration");
    add("about", "About FractureGet");
    add("delete", "Delete");
    add("show", "Show window", Key::Unknown, [this] { raise(); });
    add("start", "Start", Key::R, [this] { engine.startJobs(selection()); });
    add("pause", "Pause", Key::Unknown, [this] { engine.pauseJobs(selection()); });
    add("startAll", "Start all", Key::Unknown, [this] { engine.startAll(); });
    add("pauseAll", "Pause all", Key::Unknown, [this] { engine.pauseAll(); });
    add("restore", "Restore", Key::Unknown, [this] { engine.restoreJobs(selection()); });
    add("up", "Move up", Key::Unknown,
        [this] { engine.moveQueueOrder(selection(), QueueMoveDir::Up); });
    add("down", "Move down", Key::Unknown,
        [this] { engine.moveQueueOrder(selection(), QueueMoveDir::Down); });
    add("open", "Open file", Key::Unknown, [this] { openJob(false); });
    add("folder", "Open folder", Key::Unknown, [this] { openJob(true); });
    add("site", "Site Explorer", Key::E, [this] {
        dock->setActivePanel("site");
        requestFrame();
    });
    add("downloads", "Downloads", Key::D, [this] {
        dock->setActivePanel("queue");
        requestFrame();
    });
    add("drop", "Drop zone", Key::Unknown, [this] {
        if (app.session(drop_)) {
            auto h = drop_;
            app.loop().post(WeakRef(*this), [h](auto &host) { host.app.close(h); });
        } else
            showDropZone();
    });
    add("text", "Toggle toolbar text", Key::Unknown, [this] {
        auto s = engine.settings();
        s.showToolbarText = !s.showToolbarText;
        engine.updateSettings(s);
        applySettings();
    });
    add("quit", "Quit", Key::Q, [this] { app.loop().quit(); });
    menu.addMenu("file", "File",
                 {"new", "batch", "links", "collections", "library", "recent", "data", "exportHtml",
                  "exportLog", "quit"});
    menu.addMenu("category", "Category", {"createCategory", "category", "removeCategory"});
    menu.addMenu("edit", "Edit", {"find", "properties", "delete", "restore"});
    menu.addMenu("view", "View", {"downloads", "site", "drop", "columns", "toolbar", "text"});
    menu.addMenu("jobs", "Jobs",
                 {"start", "pause", "startAll", "pauseAll", "up", "down", "more", "fewer",
                  "retryFailed", "again", "checkUpdate", "open", "folder"});
    menu.addMenu("tools", "Tools", {"options", "limits", "defaults", "rules", "browser"});
    menu.addMenu("help", "Help", {"about"});
}
} // namespace fractureget
