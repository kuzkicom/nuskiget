// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <filesystem>
#include <nuski/ui/app_chrome.h>
#include <nuski/ui/data_views.h>
#include <nuski/ui/desktop_controls.h>
#include <nuski/ui/rich_controls.h>
#include <nuski/ui/scroll_area.h>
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
inline StackBox &tabs(Widget &parent, std::string id, const std::vector<std::string> &titles,
                      bool scrollable = false) {
    auto &bar = child<TabBar>(parent, id + ".tabs");
    bar.accessibleName = "Pages";
    bar.flexShrink = 0;
    auto &pages = child<StackBox>(parent, id + ".pages");
    pages.flexGrow = 1;
    for (auto &name : titles) {
        auto key = id + "." + std::to_string(bar.tabCount());
        bar.addTab(key, name).semanticId = key + ".tab";
        if (scrollable) {
            auto &scroll = child<ScrollArea>(pages, key + ".scroll");
            scroll.verticalPolicy = ScrollArea::ScrollPolicy::Auto;
            scroll.horizontalPolicy = ScrollArea::ScrollPolicy::Never;
            auto &box = child<FlexBox>(scroll, key, Direction::Column, 6.f);
            box.insets = {0, 2, 12, 4};
        } else {
            child<FlexBox>(pages, key, Direction::Column, 6.f);
        }
    }
    auto syncVisibility = [&bar](StackBox &stack) {
        for (std::size_t i = 0; i < stack.children().size(); ++i)
            stack.children()[i]->visible = i == bar.currentIndex();
    };
    syncVisibility(pages);
    listen(pages, bar.changed, [&bar, syncVisibility](StackBox &stack, const std::string &) {
        stack.active = bar.currentIndex();
        syncVisibility(stack);
        if (stack.active < stack.children().size())
            if (auto scroll = dynamic_cast<ScrollArea *>(stack.children()[stack.active].get()))
                (void)scroll->scrollTo(0.f);
        stack.requestFrame();
    });
    return pages;
}
inline FlexBox &page(StackBox &pages, std::size_t i) {
    auto &container = *pages.children().at(i);
    if (auto scroll = dynamic_cast<ScrollArea *>(&container))
        return static_cast<FlexBox &>(*scroll->children().front());
    return static_cast<FlexBox &>(container);
}
inline std::string lower(std::string s) {
    for (char &c : s)
        if (c >= 'A' && c <= 'Z')
            c += 32;
    return s;
}
} // namespace fractureget::controls
