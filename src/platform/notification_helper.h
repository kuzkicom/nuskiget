// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <filesystem>
#include <nuski/desktop/notification.h>
#include <nuski/ui/desktop_controls.h>
namespace fractureget {
class NotificationHelper {
    nuski::WeakRef<nuski::ui::ToastHost> host_;
#ifdef __linux__
    nuski::desktop::DbusSession bus_;
    nuski::desktop::DesktopNotification notification_;
#endif
  public:
    NotificationHelper(nuski::EventLoop &, nuski::ui::ToastHost &);
    nuski::desktop::DbusSession *bus();
    void show(std::string title, std::string message);
    static bool play(const std::filesystem::path &wav);
};
} // namespace fractureget
