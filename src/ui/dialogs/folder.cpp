// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "form.h"
#include "core/pathsafe.h"
#include "core/redacting_log.h"
#include "core/url_utils.h"
#include <nuski/core/fs.h>
#include <set>
#include <stdexcept>

namespace fractureget {
using namespace controls;
namespace {
namespace fs = std::filesystem;
std::string bytes(const fs::path &path) {
    auto s = path.u8string();
    return {s.begin(), s.end()};
}
struct Directory {
    std::string url;
    fs::path relative;
    unsigned depth{};
};
struct Item {
    std::string url;
    fs::path relative;
    std::uint64_t size;
};

// Each request owns the walk until it posts the next step. Closing the form
// invalidates the weak receiver, so a cancelled walk can never submit a job.
struct Walk : std::enable_shared_from_this<Walk> {
    std::deque<Directory> pending;
    std::vector<Item> files;
    std::set<std::string> visited;
    std::string user, password;
    bool done{};
    TableView &list;
    Label &status;
    Walk(TableView &table, Label &label) : list(table), status(label) {}
    void report(std::string message) {
        status.accessibleName = std::move(message);
        status.requestFrame();
    }
    void next(dialogs::Form &form) {
        if (!form.visible)
            return;
        if (pending.empty()) {
            done = true;
            std::vector<std::vector<std::string>> rows;
            std::uint64_t total{};
            bool unknown = false;
            for (auto &item : files) {
                rows.push_back({bytes(item.relative),
                                item.size == kUnknownSize ? "Unknown" : std::to_string(item.size)});
                if (item.size == kUnknownSize || total > UINT64_MAX - item.size)
                    unknown = true;
                else
                    total += item.size;
            }
            list.setRows(std::move(rows));
            select();
            report(std::to_string(files.size()) + " files  •  " + std::to_string(total / 1048576) +
                   " MiB" + (unknown ? " + unknown sizes" : ""));
            return;
        }
        Directory current = std::move(pending.front());
        pending.pop_front();
        report("Reading folder " + std::to_string(visited.size()) + "   •   " +
               std::to_string(files.size()) + " files found");
        auto url = current.url;
        form.host.engine.browseSite(
            url, user, password,
            [self = shared_from_this(), weak = WeakRef(form), post = form.host.app.loop().poster(),
             current = std::move(current)](SiteBrowseResult result) {
                post.post(weak, [self, current, result = std::move(result)](dialogs::Form &view) {
                    if (!view.visible)
                        return;
                    if (result.error)
                        return self->report("Could not read folder  •  " +
                                            redactLog(result.error.message));
                    auto source = downloadUrl(current.url);
                    auto listing = downloadUrl(result.resolvedUrl);
                    if (!source || !listing || source->scheme != listing->scheme ||
                        source->host != listing->host || source->port != listing->port ||
                        (listing->path != source->path && listing->path != source->path + "/"))
                        return self->report("Folder redirected outside the selected location");
                    auto prefix = listing->path;
                    if (!prefix.ends_with('/'))
                        prefix += '/';
                    for (const auto &e : result.entries) {
                        auto link = downloadUrl(e.fullUrl);
                        if (!link || link->scheme != listing->scheme ||
                            link->host != listing->host || link->port != listing->port ||
                            !link->path.starts_with(prefix))
                            continue;
                        auto leaf = link->path.substr(prefix.size());
                        if (e.isDirectory && leaf.ends_with('/'))
                            leaf.pop_back();
                        auto decoded = core::Url::percentDecode(leaf);
                        if (!decoded || decoded->empty() || *decoded == "." || *decoded == ".." ||
                            decoded->find_first_of("/\\") != std::string::npos)
                            continue;
                        link->fragment.reset();
                        if (!self->visited.insert(link->toString()).second)
                            continue;
                        auto path = current.relative / fromUtf8(sanitizeFilename(*decoded));
                        if (self->visited.size() > 10000 || current.depth >= 32)
                            return self->report(
                                "Folder limit reached (10,000 entries or 32 levels)");
                        if (e.isDirectory)
                            self->pending.push_back({link->toString(), path, current.depth + 1});
                        else
                            self->files.push_back({link->toString(), path, e.size});
                    }
                    self->next(view);
                });
            });
    }
    void select() {
        std::vector<std::string> keys;
        for (std::size_t i = 0; i < files.size(); ++i)
            keys.push_back(list.rowKey(i));
        list.selectionModel().selectAll(keys);
        list.requestFrame();
    }
};

// Inspect every component below the chosen directory before creating children.
fs::path ensureFolder(fs::path base, const fs::path &relative) {
    fs::create_directories(base);
    base = fs::canonical(base);
    for (const auto &part : relative) {
        const auto path = base / part;
        if (part.empty() || path.parent_path() != base || part == "." || part == "..")
            throw std::runtime_error("Invalid folder path");
        if (!fs::exists(fs::symlink_status(path)))
            fs::create_directory(path);
        if (!fs::is_directory(fs::symlink_status(path)) || fs::canonical(path) != path)
            throw std::runtime_error("Choose a folder without symbolic links");
        base = path;
    }
    return base;
}
} // namespace

void WorkbenchWindow::addFolder(std::string url, std::string user, std::string password) {
    auto address = downloadUrl(url);
    if (!address || modalOpen())
        return;
    auto form = std::make_unique<dialogs::Form>(*this, "folderPlan", "Download folder");
    auto &f = *form;
    f.preferred.height = 540;
    auto dir = engine.settings().defaultSaveDir;
    if (dir.empty())
        dir = bytes(core::StandardPaths::homeDir() / "Downloads");
    auto &dest = f.text(f.body, "save", "Save to", dir);
    f.picker(dest);
    auto &group = f.text(f.body, "group", "Collection", address->host);
    auto &mode = f.choice(f.body, "mode", "Start", {"Immediately", "Manual", "Scheduled"});
    auto &line = row(f.body, "plan.buttons");
    auto &tree = f.check(line, "tree", "Keep subfolders", true);
    auto &status = child<Label>(f.body, "plan.status", "Reading folder");
    auto &list = table(f.body, "plan.files", "Folder preview",
                       {{"name", "Relative path", 460}, {"size", "Bytes", 140}});
    list.setRowKeyProvider([](std::size_t index) { return std::to_string(index); });
    list.setSelectionMode(SelectionMode::Extended);
    list.preferred.height = 240;
    auto walk = std::make_shared<Walk>(list, status);
    walk->user = std::move(user);
    walk->password = std::move(password);
    walk->visited.insert(url);
    walk->pending.push_back({std::move(url), {}, 0});
    button(line, "plan.all", "Select all", [walk] { walk->select(); });
    button(line, "plan.none", "Clear", [&list] { list.clearSelection(); });
    f.submit = [&, walk] {
        if (!walk->done)
            return f.fail("Wait for the folder preview");
        auto base = fromUtf8(dest.text());
        if (!base.is_absolute())
            return f.fail("Choose an absolute folder");
        auto settings = engine.settings();
        std::vector<AddJobRequest> jobs;
        try {
            for (std::size_t i = 0; i < walk->files.size(); ++i) {
                if (!list.isRowSelected(i))
                    continue;
                auto &item = walk->files[i];
                auto &job = jobs.emplace_back();
                job.url = item.url;
                job.fileName = bytes(item.relative.filename());
                job.saveDir = bytes(ensureFolder(
                    base, tree.states.checked ? item.relative.parent_path() : fs::path{}));
                job.loginUser = walk->user;
                job.loginPassword = walk->password;
                job.collection = group.text();
                job.startMode = static_cast<StartMode>(mode.currentIndex());
                job.splits = settings.defaultSplits;
                job.duplicate = DuplicatePolicy::Skip;
            }
        } catch (const std::exception &ex) {
            return f.fail(ex.what());
        }
        if (jobs.empty())
            return f.fail("Select at least one file");
        auto result = engine.addBatchJobs(jobs);
        return result.ok() || f.fail(result.error().message);
    };
    f.action("Add selected");
    identify(f);
    push(std::move(form), ctx());
    walk->next(f);
    requestFrame();
}
} // namespace fractureget
