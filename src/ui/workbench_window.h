// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include "platform/clipboard_monitor.h"
#include "platform/notification_helper.h"
#include "platform/tray_adapter.h"
#include <deque>
#include <fg/engine_facade.h>
#include <nuski/app/application.h>
#include <nuski/core/thread_pool.h>
#include <nuski/dock/dock_workspace.h>
#include <nuski/ui/app_chrome.h>
#include <nuski/ui/desktop_controls.h>
namespace fractureget {
class CategoryTreePanel;
class DownloadQueuePanel;
class TransferInspectorPanel;
class SiteExplorerPanel;
class WorkbenchWindow final : public nuski::ui::OverlayStack {
    using Handle = nuski::window::WindowHandle;
    Handle main_, drop_;
    nuski::ui::UiContext *context_{};
    nuski::window::SystemThemeInfo systemTheme_;
    std::optional<AppSettings> appearancePreview_;
    std::map<std::string, Handle> floating_;
    std::filesystem::path layout_;
    nuski::EventLoop::TimerId tick_{};
    std::unique_ptr<TrayAdapter> tray_;
    std::unique_ptr<NotificationHelper> notifications_;
    ClipboardMonitor clipboard_;
    nuski::ui::ToolBar *toolbar_{};
    nuski::ui::StatusBar *status_{};
    nuski::ui::ToastHost *toast_{};
    std::deque<EngineNotice> pending_;
    std::unique_ptr<nuski::ThreadPool> files_, scans_;
    bool modalOpen() const;
    void presentPending();
    void openDialog(std::string id, std::string seed);
    void attach(Handle);
    void registerActions(nuski::ui::MenuBar &);
    void tearOff(std::string, std::unique_ptr<nuski::ui::Widget>);
    void notice(const EngineNotice &);
    void completed(const JobId &, const AppSettings &);
    void onTick();
    void loadLayout();
    void openJob(bool folder);

  public:
    nuski::app::Application &app;
    IDownloadEngine &engine;
    const bool headless;
    nuski::ThreadPool &fileWorkers();
    void styleSession(nuski::app::WindowSession &) const;
    Handle floatingWindow(const std::string &id) const {
        auto it = floating_.find(id);
        return it == floating_.end() ? Handle{} : it->second;
    }
    nuski::ui::ActionRegistry actions;
    nuski::dock::DockWorkspace *dock{};
    nuski::WeakRef<CategoryTreePanel> categories;
    nuski::WeakRef<DownloadQueuePanel> queue;
    nuski::WeakRef<TransferInspectorPanel> inspector;
    nuski::WeakRef<SiteExplorerPanel> explorer;
    std::shared_ptr<const WorkbenchSnapshot> snapshot;
    std::string category = "all", input;
    std::function<void(std::size_t, bool)> installBrowser;
    std::string browserStatus = "Browser integration is unavailable";
    WorkbenchWindow(nuski::app::Application &, IDownloadEngine &, bool, std::filesystem::path);
    ~WorkbenchWindow() override;
    // Engine and application must outlive all sessions.
    static Handle create(nuski::app::Application &, IDownloadEngine &, bool headless = false,
                         std::filesystem::path layout = {});
    nuski::ui::UiContext &ctx() const;
    void refresh(std::shared_ptr<const WorkbenchSnapshot>);
    void updateInspector();
    AppSettings appearanceSettings() const;
    void applyAppearance(const AppSettings &, bool preview = false);
    void applySettings();
    void setSystemThemeForTesting(const nuski::window::SystemThemeInfo &);
    void saveLayout();
    void showDropZone();
    Handle dropZone() const { return drop_; }
    void notify(std::string message);
    void dialog(std::string id);
    std::vector<JobId> selection() const;
    const JobRowView *current() const;
    void activate(const JobRowView &);
    void addFolder(std::string url, std::string user, std::string password);
    void raise();
};
} // namespace fractureget
