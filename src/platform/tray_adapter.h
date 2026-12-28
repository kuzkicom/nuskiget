// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <nuski/app/application.h>
#include <nuski/desktop/tray.h>
namespace fractureget {
class TrayAdapter {
    nuski::desktop::SystemTrayIcon tray_;

  public:
    TrayAdapter(nuski::EventLoop &, nuski::ui::Widget &, std::function<void(std::string)>);
    bool hide(nuski::app::WindowSession &);
    void update(std::string title);
};
} // namespace fractureget
