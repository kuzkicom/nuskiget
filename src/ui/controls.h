// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <filesystem>
#include <nuski/ui/app_chrome.h>
#include <nuski/ui/data_views.h>
#include <nuski/ui/desktop_controls.h>
#include <nuski/ui/rich_controls.h>
namespace fractureget::controls {
inline std::filesystem::path fromUtf8(const std::string &text) {
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}
using namespace nuski;
using namespace nuski::ui;
template <class T, class... Args> T &child(Widget &parent, std::string id, Args &&...args) {
    auto &w = parent.emplace<T>(std::forward<Args>(args)...);
    w.semanticId = std::move(id);
    return w;
}
inline void identify(Widget &w) {
    std::size_t i = 0;
    for (auto &item : w.children()) {
        if (item->semanticId.empty())
            item->semanticId = w.semanticId + "/" + std::to_string(i);
        identify(*item);
        ++i;
    }
}
template <class T, class... Args, class Fn>
void listen(T &receiver, Signal<Args...> &signal, Fn callback) {
    receiver.keep(signal.connect(WeakRef(receiver), std::move(callback)));
}
inline FlexBox &row(Widget &parent, std::string id) {
    auto &line = child<FlexBox>(parent, std::move(id), Direction::Row, 6.f);
    line.flexShrink = 0;
    line.align = Align::Center;
    return line;
}
inline LineEdit &edit(Widget &parent, std::string id, std::string name, std::string initial = {}) {
    auto &field = child<LineEdit>(parent, std::move(id), std::move(initial));
    field.placeholder = field.accessibleName = std::move(name);
    field.flexGrow = 1;
    field.preferred.width = 120;
    return field;
}
inline Button &button(Widget &parent, std::string id, std::string label, std::function<void()> fn) {
    auto &b = child<Button>(parent, std::move(id), std::move(label));
    b.flexShrink = 0;
    listen(b, b.clicked, [fn = std::move(fn)](Button &) { fn(); });
    return b;
}
inline TableView &table(Widget &parent, std::string id, std::string title,
                        std::vector<TableView::Column> columns) {
    auto &view = child<TableView>(parent, std::move(id));
    view.accessibleName = std::move(title);
    for (auto &col : columns)
        col.sortable = false;
    view.setColumns(std::move(columns));
    view.flexGrow = 1;
    view.preferred.height = 96;
    return view;
}
inline StackBox &tabs(Widget &parent, std::string id, const std::vector<std::string> &titles) {
    auto &bar = child<TabBar>(parent, id + ".tabs");
    bar.accessibleName = "Pages";
    bar.flexShrink = 0;
    auto &pages = child<StackBox>(parent, id + ".pages");
    pages.flexGrow = 1;
    for (auto &name : titles) {
        auto key = id + "." + std::to_string(bar.tabCount());
        bar.addTab(key, name).semanticId = key + ".tab";
        child<FlexBox>(pages, key, Direction::Column, 6.f);
    }
    listen(pages, bar.changed, [&bar](StackBox &stack, const std::string &) {
        stack.active = bar.currentIndex();
        stack.requestFrame();
    });
    return pages;
}
inline Widget &page(StackBox &pages, std::size_t i) { return *pages.children().at(i); }
inline std::string lower(std::string s) {
    for (char &c : s)
        if (c >= 'A' && c <= 'Z')
            c += 32;
    return s;
}
} // namespace fractureget::controls
