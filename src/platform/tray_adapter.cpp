// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "tray_adapter.h"
#include "ui/icons.h"
namespace fractureget {
TrayAdapter::TrayAdapter(nuski::EventLoop &loop, nuski::ui::Widget &owner,
                         std::function<void(std::string)> route)
    : tray_(loop,
            {"FractureGet",
             "",
             trayImage(),
             {},
             {{"show", "Show FractureGet"}, {"new", "New download"}, {"pauseAll", "Pause all"}}}) {
    auto weak = nuski::WeakRef(owner);
    owner.keep(tray_.activated.connect(weak, [route](auto &) { route("show"); }));
    owner.keep(tray_.menuActionTriggered.connect(weak, [route](auto &, std::string id) { route(id); }));
}
bool TrayAdapter::hide(nuski::app::WindowSession &session) {
    if (!tray_.isAvailable())
        return false;
    session.hide();
    return true;
}
void TrayAdapter::update(std::string title) {
#ifdef __linux__
    tray_.setTitle(title);
    tray_.setTooltip("FractureGet", title);
#else
    (void)title;
#endif
}
} // namespace fractureget
