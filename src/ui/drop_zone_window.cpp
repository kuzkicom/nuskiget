// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "drop_zone_window.h"
#include "controls.h"
#include "core/url_utils.h"
#include <cmath>
#include <fstream>
#include <nuski/canvas/canvas2d.h>
#include <set>
namespace fractureget {
using namespace controls;
using window::DragAction;
namespace {
constexpr std::size_t maxDrop = 4 * 1024 * 1024;
constexpr std::string_view formats[]{"text/uri-list", "text/plain", "text/html"};
template <class Event> DragAction offer(const Event &e) {
    if ((e.allowedActions & DragAction::Copy) == DragAction::None)
        return DragAction::None;
    for (auto mime : formats)
        for (auto &type : e.mimeTypes)
            if (type.substr(0, type.find(';')) == mime) {
                if (e.chosenMime)
                    *e.chosenMime = type;
                return DragAction::Copy;
            }
    return DragAction::None;
}
} // namespace
std::vector<std::string> extractLinks(std::string_view text) {
    std::vector<std::string> urls;
    if (text.size() > maxDrop)
        return urls;
    std::set<std::string> seen;
    auto normalized = lower(std::string(text));
    for (std::size_t i = 0; i < text.size() && urls.size() < 10000;) {
        auto rest = std::string_view(normalized).substr(i);
        if (!rest.starts_with("https://") && !rest.starts_with("http://") &&
            !rest.starts_with("ftp://") && !rest.starts_with("ftps://")) {
            ++i;
            continue;
        }
        auto length = std::min(rest.find_first_of(" \t\r\n<>\"'"), rest.size());
        if (length <= 16384) {
            auto raw = std::string(text.substr(i, length));
            for (std::size_t pos = 0; (pos = raw.find("&amp;", pos)) != raw.npos; ++pos)
                raw.replace(pos, 5, 1, '&');
            if (auto url = downloadUrl(raw); url && seen.insert(url->toString()).second)
                urls.push_back(url->toString());
        }
        i += length;
    }
    return urls;
}
DropZoneWindow::DropZoneWindow(WorkbenchWindow &w)
    : Widget(SemanticRole::Image, "Drop downloads here"), owner_(w) {
    semanticId = "drop.content";
    tooltip = "Double-click to show downloads. Right-click for commands.";
    refresh(w.snapshot);
}
window::WindowHandle DropZoneWindow::create(WorkbenchWindow &w) {
    auto root = std::make_unique<OverlayStack>();
    root->semanticId = "drop.root";
    root->emplace<DropZoneWindow>(w);
    auto cfg = app::defaultWindowConfig();
    cfg.title = "FractureGet";
    cfg.appId = "com.fractureget.host";
    cfg.decorated = false;
    cfg.resizable = false;
    cfg.width = cfg.minWidth = 248;
    cfg.height = cfg.minHeight = 104;
    auto handle = w.headless ? w.app.createHeadless(std::move(root), cfg)
                             : w.app.createWindow(std::move(root), cfg);
    if (auto session = w.app.session(handle))
        w.styleSession(*session);
    return handle;
}
void DropZoneWindow::refresh(std::shared_ptr<const WorkbenchSnapshot> snap) {
    data_ = std::move(snap);
    long double done = 0, total = 0;
    if (data_)
        for (auto &j : data_->jobs) {
            auto &r = j.record;
            if (r.status == JobStatus::Deleted || r.totalBytes == kUnknownSize)
                continue;
            total += static_cast<long double>(r.totalBytes);
            done += static_cast<long double>(std::min(r.completedBytes, r.totalBytes));
        }
    progress_ = total ? static_cast<double>(done / total) : 0;
    value = std::to_string(data_ ? data_->totalSpeedBps / 1024 : 0) + " KiB/s   " +
            std::to_string(static_cast<int>(progress_ * 100)) + "%";
    requestFrame();
}
void DropZoneWindow::paint(Painter &p, UiContext &ctx) {
    ctx.fill(p, bounds, ctx.theme.surface);
    auto box = inset(bounds, 10, 8);
    ctx.text(p, {box.x, box.y, box.width, 24}, value, ctx.theme.text, 15, true);
    RectF bar{box.x, box.bottom() - 8, box.width, 8};
    ctx.fill(p, bar, ctx.theme.border, 3);
    bar.width *= static_cast<float>(progress_);
    ctx.fill(p, bar, ctx.theme.accent, 3);
    if (!data_ || box.height <= 48)
        return;
    auto &samples = data_->globalSpeedHistory;
    const auto count = std::min<std::size_t>(samples.size(), 120);
    if (count < 2)
        return;
    auto r = ctx.physical({box.x, box.y + 28, box.width, box.height - 46});
    canvas::Canvas2D line(p, ctx.glyphs.atlas, ctx.sprites.atlas, r);
    auto speed = [&](auto i) {
        double v = samples[samples.size() - count + i].speedKbps;
        return std::isfinite(v) ? std::max(0., v) : 0.;
    };
    double peak = 0;
    owner_.invoke([&](auto &host) {
        const auto settings = host.appearanceSettings();
        if (settings.showGraphInDropZone)
            peak = std::max(1u, settings.graphScaleKbps);
    });
    if (!peak)
        return;
    for (std::size_t i = 0; i < count; ++i)
        peak = std::max(peak, speed(i));
    for (std::size_t i = 0; i < count; ++i) {
        float x = r.x + r.width * static_cast<float>(i) / static_cast<float>(count - 1),
              y = r.bottom() - 1 - static_cast<float>(speed(i) / peak) * (r.height - 2);
        if (!i)
            line.moveTo(x, y);
        else
            line.lineTo(x, y);
    }
    line.stroke(UiContext::rgba(ctx.theme.accent));
}
bool DropZoneWindow::onPointer(const PointerButtonEvent &e, UiContext &ctx) {
    if (!e.pressed)
        return false;
    if (e.button == MouseButton::Right) {
        auto menu = std::make_unique<PopupMenu>();
        menu->semanticId = "drop.menu";
        menu->addItem("show", "Show downloads");
        menu->addItem("new", "New download");
        menu->addItem("pauseAll", "Pause all");
        menu->addItem("drop", "Hide drop zone");
        identify(*menu);
        listen(*menu, menu->triggered, [weak = owner_](auto &, std::string key) {
            weak.invoke([&](auto &w) {
                if (key == "new")
                    w.raise();
                w.actions.trigger(key);
            });
        });
        if (auto stack = OverlayStack::ancestor(*this))
            stack->push(std::move(menu), ctx, RectF{e.x, e.y, 1, 1});
        return true;
    }
    if (e.button != MouseButton::Left)
        return false;
    if (e.clickCount >= 2)
        owner_.invoke([](auto &host) { host.raise(); });
    else if (ctx.window)
        ctx.window->startInteractiveMove();
    return true;
}
DragAction DropZoneWindow::onDragEnter(const window::DragEnterEvent &e, UiContext &) {
    return offer(e);
}
DragAction DropZoneWindow::onDragMove(const window::DragMoveEvent &e, UiContext &) {
    return offer(e);
}
void DropZoneWindow::receive(std::string text) {
    owner_.invoke([&](auto &host) {
        auto urls = extractLinks(text);
        host.raise();
        if (urls.empty()) {
            host.notify("No supported links found");
            return;
        }
        host.input = urls.size() == 1 ? urls.front() : std::move(text);
        host.dialog(urls.size() == 1 ? "new" : "links");
    });
}
DragAction DropZoneWindow::onDragDrop(const window::DragDropEvent &e, UiContext &) {
    if ((e.allowedActions & DragAction::Copy) == DragAction::None)
        return DragAction::None;
    for (auto mime : formats)
        for (auto &entry : e.payload.entries)
            if (entry.mimeType.substr(0, entry.mimeType.find(';')) == mime &&
                entry.bytes.size() <= maxDrop) {
                receive({entry.bytes.begin(), entry.bytes.end()});
                return DragAction::Copy;
            }
    return DragAction::None;
}
bool DropZoneWindow::onFileDrop(const window::FileDropEvent &e, UiContext &) {
    std::vector<std::filesystem::path> paths;
    for (auto &name : e.paths) {
        if (name.find('\0') != std::string::npos)
            continue;
        auto path = fromUtf8(name);
        auto suffix = path.extension().u8string();
        auto ext = lower(std::string(suffix.begin(), suffix.end()));
        if (ext == ".lst" || ext == ".html" || ext == ".htm")
            paths.push_back(path);
        if (paths.size() >= 32)
            break;
    }
    if (paths.empty())
        return false;
    bool queued = false;
    owner_.invoke([&](auto &host) {
        try {
            (void)host.fileWorkers().submitTo(
                host.app.loop(), WeakRef(*this),
                [paths = std::move(paths), owner = owner_, zone = WeakRef(*this)] {
                    std::string result;
                    for (auto &path : paths) {
                        if (!owner.alive() || !zone.alive())
                            break;
                        std::error_code ec;
                        if (!std::filesystem::is_regular_file(
                                std::filesystem::symlink_status(path, ec)))
                            continue;
                        auto length = std::filesystem::file_size(path, ec);
                        if (ec || length >= maxDrop - result.size())
                            continue;
                        std::ifstream in(path, std::ios::binary);
                        std::string bytes(static_cast<std::size_t>(length), '\0');
                        if (in.read(bytes.data(), static_cast<std::streamsize>(length))) {
                            result += bytes;
                            result += '\n';
                        }
                    }
                    return result;
                },
                [](DropZoneWindow &zone, std::string result) { zone.receive(std::move(result)); });
            queued = true;
        } catch (const std::length_error &) {
            host.notify("Too many pending file operations");
        }
    });
    return queued;
}
} // namespace fractureget
