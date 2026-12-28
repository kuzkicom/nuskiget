// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "form.h"
#include "core/pathsafe.h"
#include "core/redacting_log.h"
#include "core/url_utils.h"
#include "ui/drop_zone_window.h"
#include <nuski/core/regex.h>
#include <set>
namespace fractureget::dialogs {
void grabLinks(Form &f, std::string input) {
    f.preferred.height = 555;
    auto &pages = tabs(f.body, "links", {"Links", "Filters and naming"}, true);
    auto &source = page(pages, 0);
    auto &extra = page(pages, 1);
    auto &html = child<TextEdit>(source, "links.html", input);
    html.preferred.height = 86;
    html.placeholder = html.accessibleName = "Paste HTML or links";
    auto &host = f.text(source, "host", "Host");
    auto &ext = f.text(source, "ext", "Extension");
    auto &pattern = f.text(extra, "regex", "URL regex");
    auto settings = f.host.engine.settings();
    Strings filters{"Custom"};
    filters.insert(filters.end(), settings.linkFilters.begin(), settings.linkFilters.end());
    auto &saved = f.choice(extra, "presets", "Saved expressions", filters);
    listen(f, saved.changed,
           [filters, &pattern](Form &, auto i) { pattern.setText(i ? filters.at(i) : ""); });
    auto &save = f.check(extra, "save", "Save expression on download");
    auto &prefix = f.text(extra, "prefix", "Filename prefix");
    auto &group = f.text(extra, "group", "Collection");
    auto &dest = f.text(extra, "destination", "Save to");
    f.picker(dest);
    auto &mode = f.choice(extra, "start", "Start", {"Immediately", "Manual", "Scheduled"});
    auto &duplicates =
        f.choice(extra, "duplicates", "Existing URLs", {"Skip", "Resume existing", "Keep both"});
    auto &commands = row(source, "links.mark");
    auto &info = child<Label>(source, "links.summary", "");
    auto &list = table(source, "links.list", "Links",
                       {{"name", "Filename", 180},
                        {"url", "URL", 190},
                        {"size", "Bytes", 105},
                        {"type", "Type", 130}});
    list.preferred.height = 200;
    list.setSelectionMode(SelectionMode::Extended);
    auto urls = std::make_shared<Strings>();
    auto indices = std::make_shared<std::unordered_map<std::string, std::size_t>>();
    list.setRowKeyProvider(
        [urls](std::size_t i) { return i < urls->size() ? (*urls)[i] : std::string{}; });
    list.setRowIndexProvider([indices](std::string_view key) {
        auto it = indices->find(std::string(key));
        return it == indices->end() ? TableView::kNone : it->second;
    });
    auto metadata = std::make_shared<std::map<std::string, LinkMetadata>>();
    auto known = std::make_shared<std::set<std::string>>();
    if (auto view = f.host.engine.snapshot())
        for (const auto &row : view->jobs)
            if (row.record.status != JobStatus::Deleted)
                known->insert(row.record.url);
    auto name = [metadata, &prefix](const std::string &item) {
        auto it = metadata->find(item);
        std::string leaf;
        if (it != metadata->end())
            leaf = it->second.filename;
        if (leaf.empty())
            if (auto u = downloadUrl(item))
                leaf =
                    core::Url::percentDecode(u->path.substr(u->path.rfind('/') + 1)).value_or("");
        return sanitizeFilename(prefix.text() + leaf);
    };
    auto summary = [urls, metadata, known, &info] {
        std::uint64_t total{};
        std::size_t unknown{}, duplicate{};
        for (const auto &item : *urls) {
            duplicate += known->contains(item);
            auto it = metadata->find(item);
            if (it == metadata->end() || it->second.size == kUnknownSize ||
                it->second.size > UINT64_MAX - total)
                ++unknown;
            else
                total += it->second.size;
        }
        info.accessibleName = std::to_string(urls->size()) + " links   •   " +
                              std::to_string(duplicate) + " existing   •   " +
                              std::to_string(total / 1048576) + " MiB   •   " +
                              std::to_string(unknown) + " unknown sizes";
        info.requestFrame();
    };
    auto refresh = [&, urls, indices, metadata, known, name, summary] {
        list.clearSelection();
        urls->clear();
        indices->clear();
        auto extension = lower(ext.text());
        if (extension.starts_with('.'))
            extension.erase(0, 1);
        const auto filter = lower(host.text());
        auto regex = core::Regex::compile(pattern.text(), true);
        for (auto &item : extractLinks(html.text())) {
            if (!pattern.text().empty() && (!regex || !regex->search(item)))
                continue;
            auto url = downloadUrl(item);
            if (url && url->host.find(filter) != std::string::npos &&
                (extension.empty() || extension == urlExtension(item))) {
                indices->emplace(item, urls->size());
                urls->push_back(item);
            }
        }
        list.setVirtualModel(urls->size(), [urls, metadata, known, name](auto i, auto col) {
            if (i >= urls->size())
                return std::string{};
            auto &item = (*urls)[i];
            if (col == 0)
                return name(item);
            if (col == 1)
                return redactLog(item);
            if (col == 3 && known->contains(item))
                return std::string("In queue");
            auto it = metadata->find(item);
            if (it == metadata->end())
                return std::string{};
            const auto &m = it->second;
            if (col == 2)
                return m.size == kUnknownSize ? std::string("?") : std::to_string(m.size);
            return m.error.empty() ? m.contentType : m.error;
        });
        summary();
        if (!pattern.text().empty() && !regex)
            info.accessibleName = "Invalid regular expression";
        list.requestFrame();
    };
    for (LineEdit *p : std::array<LineEdit *, 4>{&html, &host, &ext, &pattern})
        listen(f, p->changed, [refresh](Form &, auto) { refresh(); });
    refresh();
    auto mark = [&, urls, indices](bool all) {
        if (all)
            list.selectionModel().selectAll(*urls);
        else {
            auto keys = extractLinks(html.selectedText());
            std::erase_if(keys, [&](auto &key) { return !indices->contains(key); });
            list.selectionModel().selectAll(keys);
        }
        list.requestFrame();
    };
    button(commands, "links.all", "Select all", [mark] { mark(true); });
    button(commands, "links.none", "Unselect", [&list] { list.clearSelection(); });
    button(commands, "links.highlight", "Mark highlight", [mark] { mark(false); });
    listen(f, prefix.changed, [&list](Form &, auto) { list.requestFrame(); });
    button(commands, "links.inspect", "Check sizes", [&, urls, metadata, summary] {
        if (urls->size() > 512) {
            f.fail("Filter to 512 links before checking");
            return;
        }
        f.host.engine.inspectLinks(*urls, [weak = WeakRef(f), post = f.host.app.loop().poster(),
                                           metadata, summary](LinkMetadata result) {
            if (!weak.alive())
                return false;
            post.post(weak, [metadata, summary, result = std::move(result)](Form &owner) {
                if (!owner.visible)
                    return;
                (*metadata)[result.url] = result;
                summary();
                owner.requestFrame();
            });
            return true;
        });
    });
    f.submit = [&, urls, metadata, name] {
        std::vector<AddJobRequest> jobs;
        auto prefs = f.host.engine.settings();
        for (std::size_t i = 0; i < urls->size(); ++i)
            if (list.isRowSelected(i)) {
                auto &job = jobs.emplace_back();
                job.url = urls->at(i);
                if (!prefix.text().empty() || metadata->contains(job.url))
                    job.fileName = name(job.url);
                job.collection = group.text();
                job.saveDir = dest.text();
                job.splits = prefs.defaultSplits;
                job.startMode = static_cast<StartMode>(mode.currentIndex());
                if (prefs.lastCategoryId != "cat/downloading")
                    job.categoryId = prefs.lastCategoryId;
                job.duplicate = duplicates.currentIndex() == 0   ? DuplicatePolicy::Skip
                                : duplicates.currentIndex() == 1 ? DuplicatePolicy::Resume
                                                                 : DuplicatePolicy::KeepBoth;
            }
        if (jobs.empty())
            return f.fail("Choose at least one link");
        auto result = f.host.engine.addBatchJobs(jobs);
        if (!result)
            return f.fail(result.error().message);
        if (save.states.checked && !pattern.text().empty()) {
            std::erase(prefs.linkFilters, pattern.text());
            prefs.linkFilters.insert(prefs.linkFilters.begin(), pattern.text());
            if (prefs.linkFilters.size() > 20)
                prefs.linkFilters.resize(20);
            f.host.engine.updateSettings(prefs);
        }
        return true;
    };
    f.action("Download");
}
} // namespace fractureget::dialogs
