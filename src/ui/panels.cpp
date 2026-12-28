// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "panels.h"
#include "controls.h"
#include "core/redacting_log.h"
#include "core/url_utils.h"
#include "icons.h"
#include <cmath>
#include <set>
#include <tuple>
namespace fractureget {
using namespace controls;
namespace {
void popup(Widget &source, WeakRef<UiContext> context, ActionRegistry &actions, float x, float y,
           const std::vector<std::string> &ids) {
    if (auto stack = OverlayStack::ancestor(source))
        context.invoke([&](UiContext &active) {
            auto menu = std::make_unique<PopupMenu>();
            menu->semanticId = "actions.popup";
            actions.populate(*menu, ids);
            stack->push(std::move(menu), active, RectF{x, y, 1, 1});
        });
}
bool sameOrigin(const std::string &from, const std::string &to) {
    auto a = downloadUrl(from), b = downloadUrl(to);
    return a && b && a->scheme == b->scheme && a->host == b->host && a->port == b->port;
}
constexpr auto jobMime = "application/x-fractureget-job";
std::string groupedBytes(std::uint64_t size) {
    auto digits = std::to_string(size);
    for (auto pos = digits.size(); pos > 3; pos -= 3)
        digits.insert(pos - 3, 1, ',');
    return digits + " B";
}
std::string sizeText(std::uint64_t size, bool exactBytes = false) {
    if (size == kUnknownSize)
        return "Unknown";
    if (exactBytes)
        return groupedBytes(size);
    if (size < 1024)
        return std::to_string(size) + " B";
    if (size < 1048576)
        return std::to_string(size / 1024) + " KiB";
    return std::to_string(size / 1048576) + " MiB";
}
int percent(double x) {
    return std::isfinite(x) ? int(std::clamp(x, 0., 100.)) : 0;
}
std::string cell(const JobRowView &j, std::size_t col, bool exactBytes = false) {
    const auto &r = j.record;
    switch (col) {
    case 0:
        if (j.retryInSec >= 0)
            return "Retry in " + std::to_string(j.retryInSec) + " s";
        return statusText(r.status);
    case 1:
        return resumeText(r.resume);
    case 2:
        return r.fileName;
    case 3:
        return sizeText(r.totalBytes, exactBytes);
    case 4:
        return sizeText(r.completedBytes, exactBytes);
    case 5:
        return r.totalBytes == kUnknownSize ? "Unknown" : std::to_string(percent(j.percent)) + "%";
    case 6:
        return std::to_string(r.elapsedMs / 1000) + " s";
    case 7:
        return j.etaSec < 0 ? "Unknown" : std::to_string(j.etaSec) + " s";
    case 8:
        return sizeText(r.speedBps, exactBytes) + "/s";
    case 9:
        return std::to_string(j.activeJets) + "/" + std::to_string(r.targetSplits);
    case 10:
        return std::to_string(r.retryCount);
    case 11:
        return redactLog(r.url);
    case 12:
        return r.comment;
    case 13:
        return std::to_string(r.createdEpochSec);
    case 14:
        return r.completedEpochSec ? std::to_string(r.completedEpochSec) : "";
    default:
        return {};
    }
}
bool changed(const JobRowView &a, const JobRowView &b) {
    auto key = [](const JobRowView &j) {
        const auto &r = j.record;
        return std::tie(r.status, r.resume, r.fileName, r.totalBytes, r.completedBytes, j.percent,
                        r.elapsedMs, j.etaSec, r.speedBps, j.activeJets, r.targetSplits,
                        r.retryCount, j.retryInSec, r.url, r.comment, r.createdEpochSec,
                        r.completedEpochSec);
    };
    return key(a) != key(b);
}
bool lessNumeric(const JobRowView &a, const JobRowView &b, std::size_t col) {
    const auto &ra = a.record;
    const auto &rb = b.record;
    switch (col) {
    case 3:
        return ra.totalBytes < rb.totalBytes;
    case 4:
        return ra.completedBytes < rb.completedBytes;
    case 5: {
        const double pa = std::isfinite(a.percent) ? a.percent : 0.0;
        const double pb = std::isfinite(b.percent) ? b.percent : 0.0;
        return pa < pb;
    }
    case 6:
        return ra.elapsedMs < rb.elapsedMs;
    case 7:
        return a.etaSec < b.etaSec;
    case 8:
        return ra.speedBps < rb.speedBps;
    case 9:
        return a.activeJets < b.activeJets;
    case 10:
        return ra.retryCount < rb.retryCount;
    case 13:
        return ra.createdEpochSec < rb.createdEpochSec;
    case 14:
        return ra.completedEpochSec < rb.completedEpochSec;
    default:
        return false;
    }
}
bool matches(const JobRecord &job, const std::string &category) {
    if (category == "cat/deleted")
        return job.status == JobStatus::Deleted;
    if (job.status == JobStatus::Deleted)
        return false;
    if (category == "all")
        return true;
    if (category == "cat/completed")
        return job.status == JobStatus::Completed;
    if (category == "cat/downloading")
        return job.status != JobStatus::Completed;
    return job.categoryId == category;
}
std::vector<std::vector<std::string>> logs(const std::vector<LogEntry> &entries,
                                           std::size_t filter) {
    std::vector<std::vector<std::string>> rows;
    for (auto &e : entries) {
        if (filter == 11 && e.category != LogCategory::Error)
            continue;
        if (filter && filter <= 10 && e.jetIndex != int(filter) - 1)
            continue;
        auto tag = e.category == LogCategory::Command  ? "[CMD]"
                   : e.category == LogCategory::Server ? "[SRV]"
                   : e.category == LogCategory::Error  ? "[ERR]"
                                                       : "[STATE]";
        rows.push_back({tag, e.jetIndex < 0 ? "Job" : "Jet " + std::to_string(e.jetIndex + 1),
                        redactLog(e.message)});
    }
    return rows;
}
TableView &makeLog(Widget &parent, std::string id) {
    auto &t = table(parent, id, "Live log",
                    {{"kind", "Type", 90}, {"jet", "Source", 90}, {"entry", "Event", 800}});
    t.setCellDelegate([](const CellPaintContext &c) {
        auto &theme = c.ctx.theme;
        auto ink = c.text == "[ERR]"   ? theme.danger
                   : c.text == "[CMD]" ? theme.accent
                   : c.text == "[SRV]" ? theme.success
                                       : theme.text;
        c.ctx.text(c.painter, inset(c.bounds, 8, 0), c.text,
                   ensureContrast(ink, c.selected ? theme.selection : theme.surface, 5), 13);
    });
    return t;
}
} // namespace
CategoryTreePanel::CategoryTreePanel(WorkbenchWindow &w) {
    semanticId = "categories";
    accessibleName = "Categories";
    setNodeIconProvider(iconMask);
    listen(w, selectionChanged, [](WorkbenchWindow &host, std::string id) {
        host.category = id.empty() ? "all" : std::move(id);
        host.queue.invoke([&](auto &q) { q.refresh(host); });
        host.updateInspector();
    });
    listen(w, contextMenuRequested,
           [this](WorkbenchWindow &host, std::string id, float x, float y) {
               selectId(id);
               popup(*this, context(), host.actions, x, y,
                     {"createCategory", "category", "removeCategory"});
           });
    setDropValidator([](const TreeDropTarget &t, const window::DragMoveEvent &e) {
        return !t.targetId.empty() && t.targetId != "all" && t.targetId != "cat/deleted" &&
                       std::find(e.mimeTypes.begin(), e.mimeTypes.end(), jobMime) !=
                           e.mimeTypes.end()
                   ? window::DragAction::Move
                   : window::DragAction::None;
    });
    setDropHandler([weak = WeakRef(w)](const TreeDropTarget &t, const window::DragDropEvent &e) {
        for (auto &item : e.payload.entries)
            if (item.mimeType == jobMime) {
                std::string id(item.bytes.begin(), item.bytes.end());
                weak.invoke([&](auto &host) {
                    auto ids = host.selection();
                    if (std::find(ids.begin(), ids.end(), id) != ids.end())
                        host.engine.moveJobsToCategory(ids, t.targetId, false);
                });
            }
    });
}
void CategoryTreePanel::refresh(const WorkbenchSnapshot &data) {
    std::map<std::string, std::size_t> counts;
    for (auto &j : data.jobs) {
        for (auto key : {"all", "cat/downloading", "cat/completed", "cat/deleted"})
            counts[key] += matches(j.record, key);
        auto &id = j.record.categoryId;
        if (j.record.status != JobStatus::Deleted && id != "cat/downloading" &&
            id != "cat/completed" && id != "cat/deleted")
            ++counts[id];
    }
    auto node = [&](std::string id, std::string label, std::string icon) {
        Node n;
        n.id = id;
        n.label = label;
        n.expanded = true;
        n.iconKey = icon;
        n.badgeText = std::to_string(counts[id]);
        n.droppable = id != "all" && id != "cat/deleted";
        return n;
    };
    std::vector<Node> roots{
        node("all", "All", "Queued"), node("cat/downloading", "Downloading", "Downloading"),
        node("cat/completed", "Completed", "Completed"), node("cat/deleted", "Deleted", "Deleted")};
    std::set<std::string> seen{"all", "cat/downloading", "cat/completed", "cat/deleted"};
    for (auto name : {"Software", "Game", "Driver", "Mp3"}) {
        auto id = "cat/" + lower(name);
        for (auto &cat : data.categories)
            if (lower(cat.name) == lower(name) && cat.parentId == "cat/completed")
                id = cat.id;
        if (seen.insert(id).second)
            roots[2].children.push_back(node(id, name, "folder"));
    }
    auto populate = [&](auto &self, Node &n, int depth) -> void {
        if (depth >= 32)
            return;
        for (auto &cat : data.categories)
            if (cat.parentId == n.id && !cat.id.empty() && seen.insert(cat.id).second)
                n.children.push_back(node(cat.id, cat.name, "folder"));
        for (auto &nested : n.children)
            self(self, nested, depth + 1);
    };
    for (auto &n : roots)
        populate(populate, n, 0);
    for (auto &cat : data.categories)
        if (!cat.id.empty() && seen.insert(cat.id).second) {
            roots.push_back(node(cat.id, cat.name, "folder"));
            populate(populate, roots.back(), 0);
        }
    reconcileRoots(std::move(roots));
    if (selectedId().empty())
        selectId("all");
}
DownloadQueuePanel::DownloadQueuePanel(WorkbenchWindow &w)
    : FlexBox(Direction::Column, 6, 6),
      query(edit(row(*this, "queue.filters"), "queue.search", "Search downloads")),
      extension(edit(*query.parent(), "queue.extension", "Extension")), list(emplace<TableView>()) {
    semanticId = "queue";
    list.semanticId = "queue.jobs";
    list.accessibleName = "Downloads";
    list.flexGrow = 1;
    list.preferred.height = 128;
    list.setColumns({{"status", "Status", 140},
                     {"resume", "Resume", 110},
                     {"name", "Name", 210},
                     {"size", "Size", 104},
                     {"completed", "Completed", 132},
                     {"percent", "Percent", 126},
                     {"elapsed", "Elapsed", 104},
                     {"left", "Left", 96},
                     {"speed", "Speed", 120},
                     {"jets", "Num", 86},
                     {"retry", "Retry", 88},
                     {"url", "URL", 380},
                     {"comment", "Comment", 240},
                     {"created", "Create Time", 155},
                     {"finished", "Complete Time", 165}});
    list.setSelectionMode(SelectionMode::Extended);
    list.setRowKeyProvider([this](auto i) {
        auto j = item(i);
        return j ? j->record.id : std::string{};
    });
    list.setRowIndexProvider([this](std::string_view key) {
        auto it = viewIndex_.find(std::string(key));
        return it == viewIndex_.end() ? TableView::kNone : it->second;
    });
    list.setRowDragProvider([this](std::size_t i) -> std::optional<DragPayload> {
        auto j = item(i);
        if (!j)
            return {};
        if (!list.isRowSelected(i))
            list.selectRow(i);
        DragPayload drag;
        drag.ghostLabel = j->record.fileName;
        auto &id = j->record.id;
        drag.payload.entries.push_back({jobMime, {id.begin(), id.end()}});
        return drag;
    });
    list.setCellDelegate([this](const CellPaintContext &c) {
        auto &theme = c.ctx.theme;
        if (showGridLines_) {
            const float hairline = c.ctx.scale > 1.f ? 1.f / c.ctx.scale : 1.f;
            c.ctx.fill(c.painter,
                       {c.bounds.x, c.bounds.bottom() - hairline, c.bounds.width, hairline},
                       theme.divider);
            c.ctx.fill(c.painter,
                       {c.bounds.right() - hairline, c.bounds.y, hairline, c.bounds.height},
                       theme.divider);
        }
        auto box = inset(c.bounds, 6, 0);
        auto ink = c.selected ? theme.onSelection : theme.text;
        if (c.col <= 1) {
            auto key = std::string(c.text);
            auto &icon = badges_[key];
            if (!icon)
                icon.setProvider("fg/" + key, [key](unsigned px) { return iconMask(key, px); });
            icon.draw(c.painter, c.ctx, {box.x, box.y + (box.height - 16) / 2, 16, 16}, ink);
            box.x += 21;
            box.width -= 21;
        }
        if (c.col == 5) {
            if (auto j = item(c.row); j && j->record.totalBytes != kUnknownSize) {
                RectF bar{box.x, box.bottom() - 5, box.width, 3};
                c.ctx.fill(c.painter, bar, theme.border);
                bar.width *= static_cast<float>(percent(j->percent)) / 100.f;
                c.ctx.fill(c.painter, bar, c.selected ? ink : theme.accent);
            }
        }
        c.ctx.text(c.painter, box, c.text, ink, 13, c.col == 5);
    });
    auto filter = [this](WorkbenchWindow &host, auto...) {
        refresh(host);
        host.updateInspector();
    };
    listen(w, query.changed, filter);
    listen(w, extension.changed, filter);
    listen(w, list.sortChanged, filter);
    listen(w, list.selectionChanged, [](WorkbenchWindow &host, auto) { host.updateInspector(); });
    listen(w, list.rowActivated, [this](WorkbenchWindow &host, std::size_t i) {
        if (auto j = item(i)) {
            list.selectRow(i);
            host.activate(*j);
        }
    });
    listen(w, list.rowContextMenuRequested,
           [this](WorkbenchWindow &host, std::size_t i, float x, float y) {
               if (!list.isRowSelected(i)) {
                   list.selectRow(i);
               }
               popup(*this, context(), host.actions, x, y,
                     {"start", "pause", "properties", "open", "folder", "checkUpdate", "again",
                      "delete", "restore"});
           });
}
const JobRowView *DownloadQueuePanel::item(std::size_t i) const {
    return data_ && i < order_.size() ? &data_->jobs[order_[i]] : nullptr;
}
std::vector<JobId> DownloadQueuePanel::selection() const {
    std::vector<JobId> ids;
    for (std::size_t i = 0; i < order_.size(); ++i)
        if (list.isRowSelected(i))
            ids.push_back(item(i)->record.id);
    return ids;
}
void DownloadQueuePanel::refresh(WorkbenchWindow &w) {
    const auto settings = w.appearanceSettings();
    const bool formatChanged = displaySizeInBytes_ != settings.displaySizeInBytes;
    displaySizeInBytes_ = settings.displaySizeInBytes;
    if (showGridLines_ != settings.showGridLines) {
        showGridLines_ = settings.showGridLines;
        list.requestFrame();
    }
    auto next = w.snapshot;
    if (!next)
        return;
    auto search = lower(query.text()), ext = lower(extension.text());
    if (ext.starts_with('.'))
        ext.erase(0, 1);
    std::vector<std::size_t> order;
    const auto &jobs = next->jobs;
    for (std::size_t i = 0; i < jobs.size(); ++i) {
        auto &r = jobs[i].record;
        if (!matches(r, w.category) ||
            (!search.empty() &&
             lower(r.fileName + " " + r.url + " " + r.comment + " " + r.tags + " " + r.collection)
                     .find(search) == search.npos))
            continue;
        if (!ext.empty() && !lower(r.fileName).ends_with("." + ext) && urlExtension(r.url) != ext)
            continue;
        order.push_back(i);
    }
    auto col = list.sortColumn();
    auto sort = list.sortOrder();
    std::stable_sort(order.begin(), order.end(), [&](auto a, auto b) {
        if (sort == SortOrder::None)
            return jobs[a].record.queueOrder < jobs[b].record.queueOrder;
        if (sort == SortOrder::Descending)
            std::swap(a, b);
        if (col <= 2 || col == 11 || col == 12)
            return cell(jobs[a], col) < cell(jobs[b], col);
        return lessNumeric(jobs[a], jobs[b], col);
    });
    bool reset = !data_ || order_.size() != order.size() || formatChanged;
    std::vector<std::size_t> dirty;
    for (std::size_t i = 0; !reset && i < order.size(); ++i) {
        auto &before = *item(i);
        auto &after = jobs[order[i]];
        if (before.record.id != after.record.id)
            reset = true;
        else if (changed(before, after))
            dirty.push_back(i);
    }
    order_ = std::move(order);
    data_ = std::move(next);
    if (reset) {
        // setVirtualModel synchronously resolves the selection's focus and anchor.
        viewIndex_.clear();
        viewIndex_.reserve(order_.size());
        std::vector<JobId> keys;
        keys.reserve(order_.size());
        for (auto i : order_) {
            keys.push_back(data_->jobs[i].record.id);
            viewIndex_.emplace(keys.back(), keys.size() - 1);
        }
        list.setVirtualModel(order_.size(), [this](auto i, auto c) {
            auto j = item(i);
            return j ? cell(*j, c, displaySizeInBytes_) : std::string{};
        });
        list.selectionModel().reconcile(keys);
        if (!order_.empty() && !list.selectionModel().effectiveSelectedCount())
            list.selectRow(0);
    } else
        for (auto i : dirty)
            list.rowUpdated(i);
}

TransferInspectorPanel::TransferInspectorPanel(WorkbenchWindow &w)
    : FlexBox(Direction::Column, 5, 6) {
    semanticId = "transfer";
    auto &pages = tabs(*this, "transfer", {"Graph & Map", "Live Log", "Detailed Info", "Mirrors"});
    auto &graph = page(pages, 0);
    chart_ = &child<canvas::ChartView>(graph, "transfer.speed");
    chart_->accessibleName = "Speed in KiB per second";
    chart_->flexGrow = 1;
    chart_->preferred.height = 82;
    map_ = &child<JetBlockMapWidget>(graph, "transfer.map");
    child<Label>(graph, "transfer.legend", JetBlockMapWidget::legend, 13.f).flexShrink = 0;
    auto &log = page(pages, 1);
    auto &tools = row(log, "log.tools");
    std::vector<std::string> choices{"All"};
    for (int i = 1; i <= 10; ++i)
        choices.push_back("Jet " + std::to_string(i));
    choices.push_back("Errors");
    filter_ = &child<ComboBox>(tools, "log.filter", choices);
    filter_->accessibleName = "Log source";
    auto weak = WeakRef(w);
    button(tools, "log.save", "Save",
           [weak] { weak.invoke([](auto &h) { h.dialog("exportLog"); }); });
    button(tools, "log.clear", "Clear", [weak] {
        weak.invoke([](auto &h) {
            if (auto j = h.current()) {
                h.engine.clearJobLogs(j->record.id);
                h.updateInspector();
            }
        });
    });
    log_ = &makeLog(log, "log.rows");
    listen(w, filter_->changed, [](auto &host, auto) { host.updateInspector(); });
    auto &details = page(pages, 2);
    auto &actions = row(details, "detail.actions");
    button(actions, "detail.copy", "Copy", [this, weak] {
        weak.invoke([&](auto &host) {
            std::string text;
            for (auto &item : info_)
                text += item[0] + "\t" + item[1] + "\n";
            if (auto window = host.ctx().window)
                window->setClipboardText(text);
        });
    });
    button(actions, "detail.verify", "Verify SHA-256", [weak] {
        weak.invoke([](auto &h) {
            if (auto j = h.current())
                h.engine.verifySha256(j->record.id);
        });
    });
    details_ = &table(details, "detail.rows", "Job properties",
                      {{"key", "Field", 170}, {"value", "Value", 600}});
    auto &mirrors = page(pages, 3);
    auto &bar = row(mirrors, "mirrors.actions");
    auto &field = edit(bar, "mirrors.url", "Mirror URL");
    button(bar, "mirrors.add", "Add", [weak, &field] {
        weak.invoke([&](auto &h) {
            if (auto j = h.current())
                if (auto url = downloadUrl(field.text())) {
                    h.engine.addMirror(j->record.id, url->toString());
                    field.setText("");
                }
        });
    });
    button(bar, "mirrors.remove", "Remove", [this, weak] {
        weak.invoke([&](auto &h) {
            auto i = mirrors_->selectedRow();
            if (auto j = h.current(); j && i < j->record.mirrors.size())
                h.engine.removeMirror(j->record.id, i);
        });
    });
    button(bar, "mirrors.test", "Test mirrors", [weak] {
        weak.invoke([](auto &h) {
            if (auto j = h.current())
                h.engine.testMirrors(j->record.id);
        });
    });
    mirrors_ = &table(mirrors, "mirrors.rows", "Mirrors",
                      {{"url", "URL", 360}, {"ping", "Latency", 108}, {"result", "Result", 220}});
    listen(w, static_cast<TabBar &>(*children().front()).changed,
           [](auto &host, auto) { host.updateInspector(); });
}
void TransferInspectorPanel::refresh(WorkbenchWindow &w) {
    auto j = w.current();
    auto id = j ? j->record.id : JobId{};
    bool switched = !job_.has_value() || id != *job_;
    if (switched) {
        job_ = id;
        history_.clear();
        auto samples = j ? w.engine.jobSpeedHistory(id) : std::vector<SpeedSample>{};
        if (!j && w.snapshot)
            samples = w.snapshot->globalSpeedHistory;
        for (auto i = samples.size() > 239 ? samples.size() - 239 : 0; i < samples.size(); ++i)
            if (std::isfinite(samples[i].speedKbps))
                history_.push_back({double(history_.size()) * .25, samples[i].speedKbps});
        sample(w);
    }
    if (j)
        map_->update(j->record.totalBytes, j->extents,
                     std::uint64_t(w.engine.settings().blockMapSizeKb) * 1024);
    else
        map_->update(0, {});
    auto active = static_cast<TabBar &>(*children().front()).currentIndex();
    if (!j || active == 1 || switched)
        log_->setRows(j ? logs(w.engine.jobLogs(id), filter_->currentIndex())
                        : std::vector<std::vector<std::string>>{});
    if (!j || active == 2 || switched) {
        info_.clear();
        if (j) {
            auto &r = j->record;
            bool exactBytes = false;
            w.queue.invoke([&](auto &panel) { exactBytes = panel.displaySizeInBytes(); });
            info_ = {{"Name", r.fileName},
                     {"Status", statusText(r.status)},
                     {"URL", redactLog(r.url)},
                     {"Destination", r.saveDir},
                     {"Size", cell(*j, 3, exactBytes)},
                     {"Written", cell(*j, 4, exactBytes)},
                     {"Resume", cell(*j, 1)},
                     {"Expected SHA-256", r.expectedSha256},
                     {"Verified SHA-256", r.verifiedSha256},
                     {"Collection", r.collection},
                     {"Tags", r.tags},
                     {"Priority", r.priority == 2   ? "High"
                                  : r.priority == 0 ? "Background"
                                                    : "Normal"},
                     {"Limit", r.limitKbps ? std::to_string(r.limitKbps) + " KiB/s" : "Global"},
                     {"Remote file", j->updateStatus},
                     {"Last error", redactLog(r.lastError)}};
        }
        details_->setRows(info_);
    }
    if (!j || active == 3 || switched) {
        std::vector<std::vector<std::string>> rows;
        if (j)
            for (auto &m : j->record.mirrors)
                rows.push_back(
                    {redactLog(m.url),
                     m.lastPingMs < 0 ? "Untested" : std::to_string(m.lastPingMs) + " ms",
                     m.usable ? "Ready" : redactLog(m.lastError)});
        mirrors_->setRows(std::move(rows));
    }
}
void TransferInspectorPanel::sample(WorkbenchWindow &w) {
    auto j = w.current();
    double x = history_.empty() ? 0 : history_.back().x + .25;
    const auto speed = j ? j->record.speedBps : w.snapshot ? w.snapshot->totalSpeedBps : 0;
    history_.push_back({x, static_cast<double>(speed) / 1024.});
    if (history_.size() > 240)
        history_.erase(history_.begin());
    // ChartView derives Y from visible series. An area spanning the viewport
    // supplies zero and the configured ceiling without hoverable fake samples.
    const double scale = std::max(1u, w.engine.settings().graphScaleKbps);
    const canvas::ChartRange range{std::max(0., x - 60), std::max(60., x)};
    auto limits = std::make_shared<const std::vector<canvas::Sample>>(
        std::initializer_list<canvas::Sample>{{range.min - 1, scale}, {range.max + 1, scale}});
    chart_->setSeries({{"KiB/s", std::make_shared<const std::vector<canvas::Sample>>(history_)},
                       {"", limits, {0, 0, 0, 0}, canvas::ChartType::Area}});
    chart_->setRange(range);
    chart_->requestFrame();
}
SiteExplorerPanel::SiteExplorerPanel(WorkbenchWindow &w) : FlexBox(Direction::Column, 6, 6) {
    semanticId = "site";
    auto weak = WeakRef(w);
    auto &header = row(*this, "site.addressBar");
    address_ = &edit(header, "site.url", "Address");
    address_->preferred.width = 210;
    user_ = &edit(header, "site.user", "User");
    password_ = &edit(header, "site.pass", "Password");
    password_->passwordMode = password_->sensitiveData = true;
    listen(*this, address_->changed, [](SiteExplorerPanel &panel, const std::string &next) {
        ++panel.generation_;
        if (!sameOrigin(panel.origin_, next)) {
            panel.password_->setText("");
            panel.user_->setText("");
        }
    });
    button(header, "site.browse", "Go",
           [weak, this] { weak.invoke([&](auto &host) { browse(host); }); });
    listen(w, address_->enterPressed, [this](auto &host) { browse(host); });
    auto &commands = row(*this, "site.commands");
    button(commands, "site.favorites", "Favourites", [panel = WeakRef(*this), weak] {
        panel.invoke(
            [&](auto &site) { weak.invoke([&](auto &host) { site.showFavorites(host); }); });
    });
    button(commands, "site.getFiles", "Download selected",
           [weak, this] { weak.invoke([&](auto &host) { download(host, false); }); });
    button(commands, "site.getFolder", "Download folder",
           [weak, this] { weak.invoke([&](auto &host) { download(host, true); }); });
    auto &views = child<FlexBox>(*this, "site.views", Direction::Row, 5.f);
    views.flexGrow = 1;
    views.preferred.height = 120;
    folders_ = &child<TreeView>(views, "site.folders");
    folders_->accessibleName = "Remote folders";
    folders_->preferred.width = 165;
    files_ =
        &table(views, "site.files", "Remote files",
               {{"name", "Name", 230}, {"size", "Size", 104}, {"permissions", "Permissions", 130}});
    files_->setSelectionMode(SelectionMode::Extended);
    listen(w, folders_->activated, [this](auto &host, std::string id) {
        address_->setText(id);
        browse(host);
    });
    listen(w, files_->rowActivated, [this](auto &host, std::size_t i) {
        if (i >= entries_.size())
            return;
        if (entries_[i].isDirectory) {
            address_->setText(entries_[i].fullUrl);
            browse(host);
        } else {
            files_->selectRow(i);
            download(host, false);
        }
    });
    log_ = &makeLog(*this, "site.log");
    log_->preferred.height = 70;
}
void SiteExplorerPanel::showFavorites(WorkbenchWindow &host) {
    auto stack = OverlayStack::ancestor(*this);
    if (!stack)
        return;
    auto menu = std::make_unique<PopupMenu>();
    menu->semanticId = "site.favorites.menu";
    auto favorites = host.engine.favorites();
    for (std::size_t i = 0; i < favorites.size(); ++i)
        menu->addItem(std::to_string(i), favorites[i].name);
    menu->addItem("manage", "Organize favourites");
    listen(*menu, menu->triggered,
           [panel = WeakRef(*this), weak = WeakRef(host),
            favorites = std::move(favorites)](auto &, std::string key) {
               panel.invoke([&](SiteExplorerPanel &site) {
                   weak.invoke([&](auto &w) {
                       if (key == "manage") {
                           w.input = site.address_->text();
                           w.dialog("favorites");
                           return;
                       }
                       for (std::size_t i = 0; i < favorites.size(); ++i)
                           if (key == std::to_string(i))
                               site.visit(w, favorites[i].url, favorites[i].username);
                   });
               });
           });
    context().invoke(
        [&](UiContext &active) { stack->push(std::move(menu), active, address_->bounds); });
}
void SiteExplorerPanel::visit(WorkbenchWindow &host, std::string url, std::string user) {
    password_->setText("");
    address_->setText(std::move(url));
    user_->setText(std::move(user));
    browse(host);
}
void SiteExplorerPanel::browse(WorkbenchWindow &host) {
    auto url = downloadUrl(address_->text());
    if (!url) {
        host.notify("Enter an HTTP, HTTPS, FTP or FTPS address");
        return;
    }
    origin_ = url->toString();
    auto generation = ++generation_;
    entries_.clear();
    files_->setRows({});
    folders_->setRoots({});
    log_->setRows({{"[STATE]", "Site", "Connecting"}});
    host.engine.browseSite(
        url->toString(), user_->text(), password_->text(),
        [generation, post = host.app.loop().poster(),
         weak = WeakRef(*this)](SiteBrowseResult result) {
            post.post(weak, [generation, result = std::move(result)](SiteExplorerPanel &panel) {
                if (panel.generation_ != generation)
                    return;
                auto rows = logs(result.logs, 0);
                if (result.error)
                    rows.push_back({"[ERR]", "Site", redactLog(result.error.message)});
                panel.log_->setRows(std::move(rows));
                panel.requestFrame();
                if (result.error)
                    return;
                auto location = downloadUrl(result.resolvedUrl);
                if (!location)
                    return;
                panel.address_->setText(location->toString());
                TreeView::Node root;
                root.id = location->toString();
                root.label = location->host;
                root.expanded = true;
                std::set<std::string> seen{root.id};
                std::vector<std::vector<std::string>> files;
                for (auto &entry : result.entries) {
                    auto link = downloadUrl(entry.fullUrl);
                    if (!link || !seen.insert(link->toString()).second)
                        continue;
                    if (entry.isDirectory) {
                        TreeView::Node n;
                        n.id = link->toString();
                        n.label = entry.name;
                        root.children.push_back(std::move(n));
                    }
                    panel.entries_.push_back(entry);
                    panel.entries_.back().fullUrl = link->toString();
                    files.push_back({entry.name,
                                     entry.isDirectory ? "Folder" : sizeText(entry.size),
                                     entry.permissions});
                }
                panel.folders_->setRoots({root});
                panel.files_->setRows(std::move(files));
                panel.requestFrame();
            });
        });
}
void SiteExplorerPanel::download(WorkbenchWindow &host, bool folder) {
    std::vector<AddJobRequest> batch;
    const auto settings = host.engine.settings();
    auto add = [&](std::string target) {
        auto link = downloadUrl(target);
        if (!link)
            return;
        AddJobRequest req;
        req.url = link->toString();
        if (sameOrigin(origin_, req.url)) {
            req.loginUser = user_->text();
            req.loginPassword = password_->text();
        }
        req.duplicate = DuplicatePolicy::Skip;
        req.splits = settings.defaultSplits;
        if (settings.lastCategoryId != "cat/downloading")
            req.categoryId = settings.lastCategoryId;
        batch.push_back(std::move(req));
    };
    if (folder)
        add(folders_->selectedId().empty() ? address_->text()
                                           : std::string(folders_->selectedId()));
    else
        for (std::size_t i = 0; i < entries_.size(); ++i)
            if (files_->isRowSelected(i) && !entries_[i].isDirectory)
                add(entries_[i].fullUrl);
    if (batch.empty())
        host.notify("Select a remote item first");
    else if (folder) {
        auto &root = batch.front();
        host.addFolder(root.url, root.loginUser, root.loginPassword);
    } else if (!host.engine.addBatchJobs(batch))
        host.notify("Unable to add the selected items");
}
} // namespace fractureget
