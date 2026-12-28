// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "form.h"
#include "core/redacting_log.h"
#include "core/url_utils.h"
#include <algorithm>
#include <map>
#include <set>

namespace fractureget::dialogs {
namespace {
namespace fs = std::filesystem;
void openPicker(Form &form, LineEdit &field, ComboBox *operation = nullptr) {
    button(*field.parent(), field.semanticId + ".browse", "Browse", [&form, &field, operation] {
        window::FileDialogOptions opts;
        const auto op = operation ? operation->currentIndex() : 5;
        auto done = [](LineEdit &target, std::optional<std::string> result) {
            if (result)
                target.setText(*result);
        };
        auto &pool = form.host.fileWorkers();
        auto &loop = form.host.app.loop();
        try {
            if (op == 6)
                (void)window::selectFolderDialogAsync(pool, loop, WeakRef(field), opts, done);
            else if (op == 0 || op == 4)
                (void)window::saveFileDialogAsync(pool, loop, WeakRef(field), opts, done);
            else
                (void)window::openFileDialogAsync(
                    pool, loop, WeakRef(field), opts,
                    [](LineEdit &line, std::vector<std::string> files) {
                        if (!files.empty())
                            line.setText(files.front());
                    });
        } catch (const std::length_error &) {
            form.fail("Too many pending operations");
        }
    });
}
std::string mib(std::uint64_t n) {
    return std::to_string(n / 1048576) + " MiB";
}
} // namespace

void dataFiles(Form &f) {
    auto &op = f.choice(f.body, "operation", "Operation",
                        {"Back up catalog (.fgdb)", "Restore catalog (.fgdb)",
                         "Merge catalog (.fgdb)", "Import URL list", "Export selected URLs",
                         "Import a local file", "Import a folder"});
    auto &file = f.text(f.body, "path", "Location");
    openPicker(f, file, &op);
    auto &group = f.text(f.body, "collection", "Collection");
    auto &recursive = f.check(f.body, "recursive", "Include nested folders", true);
    auto &categories = f.check(f.body, "categories", "Create categories for subfolders", true);
    auto &replace = f.check(f.body, "confirm", "Replace the current catalog and settings");
    auto &hint = child<Label>(f.body, "data.hint", "");
    hint.wordWrap = true;
    auto sync = [&](std::size_t i) {
        group.parent()->visible = i == 3;
        categories.visible = recursive.visible = i == 6;
        replace.visible = i == 1;
        replace.setChecked(false);
        file.setText("");
        const Strings hints{
            "The catalog includes settings and download records. Back up the downloaded files "
            "separately.",
            "Pause transfers first. Restoring replaces your records. Back up the current catalog "
            "before continuing.",
            "Pause transfers first. Existing records take precedence.",
            "Add one URL per line as paused downloads. Existing URLs will be skipped.",
            "Select downloads in the queue before opening this dialog.",
            "Keep the file in its current location.",
            "Add files from this folder to the library without moving them."};
        hint.accessibleName = hints.at(i);
        f.requestFrame();
    };
    sync(0);
    listen(f, op.changed, [sync](Form &, auto i) { sync(i); });
    auto ids = f.host.selection();
    f.submit = [&, ids] {
        if (file.text().empty())
            return f.fail("Choose a location");
        auto path = fromUtf8(file.text());
        auto &engine = f.host.engine;
        auto check = [&](auto result) {
            if (!result)
                return f.fail(result.error().message);
            f.host.notify("Catalog operation complete");
            return true;
        };
        auto category = f.host.category;
        if (category == "all" || category == "cat/deleted")
            category.clear();
        switch (op.currentIndex()) {
        case 0:
            if (path.extension().empty())
                path += ".fgdb";
            return check(engine.saveDatabaseAs(path));
        case 1:
            if (!replace.states.checked)
                return f.fail("Confirm catalog replacement");
            if (!check(engine.openDatabase(path)))
                return false;
            f.host.applySettings();
            return true;
        case 2:
            return check(engine.mergeDatabase(path));
        case 3: {
            auto list = engine.importUrlList(path);
            if (!list)
                return f.fail(list.error().message);
            if (list.value().empty())
                return f.fail("No URLs found");
            auto s = engine.settings();
            std::vector<AddJobRequest> jobs;
            for (const auto &url : list.value()) {
                auto &job = jobs.emplace_back();
                job.url = url;
                job.collection = group.text();
                job.splits = s.defaultSplits;
                job.startMode = StartMode::Manual;
                job.duplicate = DuplicatePolicy::Skip;
            }
            return check(engine.addBatchJobs(jobs));
        }
        case 4:
            return ids.empty() ? f.fail("Select downloads to export")
                               : check(engine.exportUrlList(path, ids));
        case 5:
            return check(engine.importExistingFile(path, category, "", "", false));
        case 6:
            return check(engine.importExistingFolder(path, category, recursive.states.checked,
                                                     categories.states.checked));
        default:
            return false;
        }
    };
    f.action("Continue");
}

void collections(Form &f) {
    const auto data = f.host.engine.snapshot();
    auto selected = f.host.selection();
    std::set<std::string> names;
    for (const auto &row : data->jobs)
        if (row.record.status != JobStatus::Deleted && !row.record.collection.empty())
            names.insert(row.record.collection);
    Strings groups{"Selected downloads"};
    groups.insert(groups.end(), names.begin(), names.end());
    auto &pick = f.choice(f.body, "group", "Collection", groups);
    auto &summary = child<Label>(f.body, "collections.summary", "");
    summary.wordWrap = true;
    auto &op = f.choice(f.body, "operation", "Action",
                        {"Assign / rename", "Start", "Pause", "Schedule", "Retry failures",
                         "Check for updates", "Save URL list", "Remove from collection"});
    auto &name = f.text(f.body, "name", "Collection name");
    auto &path = f.text(f.body, "path", "URL list");
    f.picker(path, true);
    auto sync = [&](std::size_t i) {
        name.parent()->visible = i == 0;
        path.parent()->visible = i == 6;
        f.requestFrame();
    };
    sync(0);
    listen(f, op.changed, [sync](Form &, auto i) { sync(i); });
    auto members = [groups, selected, &pick](const JobRecord &j) {
        if (j.status == JobStatus::Deleted)
            return false;
        if (!pick.currentIndex())
            return std::ranges::find(selected, j.id) != selected.end();
        return j.collection == groups.at(pick.currentIndex());
    };
    auto describe = [&, members, groups](std::size_t index) {
        name.setText(index ? groups.at(index) : "");
        std::size_t count{}, failed{}, complete{};
        std::uint64_t total{}, bytes{}, speed{};
        bool unknown{};
        auto view = f.host.engine.snapshot();
        for (const auto &r : view->jobs)
            if (members(r.record)) {
                const auto &j = r.record;
                ++count;
                failed += j.status == JobStatus::Error;
                complete += j.status == JobStatus::Completed;
                if (j.totalBytes == kUnknownSize)
                    unknown = true;
                else
                    total += j.totalBytes;
                bytes += j.completedBytes;
                speed += j.speedBps;
            }
        summary.accessibleName =
            std::to_string(count) + " files   •   " + std::to_string(complete) +
            " complete   •   " + std::to_string(failed) + " failed\n" + mib(bytes) + " of " +
            (unknown ? "unknown" : mib(total)) +
            (!unknown && speed && total > bytes
                 ? "   •   " + std::to_string((total - bytes) / speed) + " s left"
                 : "");
        f.requestFrame();
    };
    describe(0);
    listen(f, pick.changed, [describe](Form &, auto i) { describe(i); });
    f.submit = [&, members] {
        auto &engine = f.host.engine;
        auto data = engine.snapshot();
        std::vector<JobId> ids;
        for (const auto &r : data->jobs)
            if (members(r.record) &&
                (op.currentIndex() != 4 || r.record.status == JobStatus::Error))
                ids.push_back(r.record.id);
        if (ids.empty())
            return f.fail("No matching downloads");
        switch (op.currentIndex()) {
        case 0:
            if (name.text().empty())
                return f.fail("Enter a name");
            engine.organizeJobs(ids, name.text(), false);
            break;
        case 1:
        case 4:
            engine.startJobs(ids);
            break;
        case 2:
            engine.pauseJobs(ids);
            break;
        case 3:
            if (!engine.settings().schedule.enabled)
                return f.fail("Enable the schedule in Options first");
            engine.organizeJobs(ids, "", true);
            break;
        case 5:
            engine.checkForUpdate(ids);
            break;
        case 6:
            if (path.text().empty() || !engine.exportUrlList(fromUtf8(path.text()), ids))
                return f.fail("Could not export the list");
            break;
        case 7:
            engine.organizeJobs(ids, "", false);
            break;
        }
        return true;
    };
    f.action("Apply");
}

void library(Form &f) {
    auto view = f.host.engine.snapshot();
    auto &filter =
        f.choice(f.body, "filter", "Show",
                 {"Completed", "Missing files", "Same SHA-256", "Updates available", "Failed"});
    auto &summary = child<Label>(f.body, "library.count", "");
    auto &list =
        table(f.body, "library.list", "Library",
              {{"name", "File", 225}, {"state", "State", 155}, {"group", "Collection", 180}});
    list.preferred.height = 185;
    auto &action = f.choice(
        f.body, "action", "Action",
        {"Show in queue", "Verify SHA-256", "Locate moved file", "Check for update", "Retry"});
    auto &path = f.text(f.body, "path", "New location");
    openPicker(f, path);
    path.parent()->visible = false;
    listen(f, action.changed, [&](Form &form, auto i) {
        path.parent()->visible = i == 2;
        form.requestFrame();
    });
    auto ids = std::make_shared<Strings>();
    auto refresh = [&, view, ids](std::size_t index) {
        ids->clear();
        std::map<std::string, std::size_t> counts;
        for (const auto &row : view->jobs)
            if (row.record.status == JobStatus::Completed && !row.record.verifiedSha256.empty())
                ++counts[row.record.verifiedSha256];
        std::uint64_t bytes{};
        std::vector<Strings> rows;
        for (const auto &r : view->jobs) {
            auto &j = r.record;
            if (j.status != (index == 4 ? JobStatus::Error : JobStatus::Completed))
                continue;
            std::error_code ec;
            if (index == 1 && fs::is_regular_file(fromUtf8(j.saveDir) / fromUtf8(j.fileName), ec))
                continue;
            if (index == 2 && counts[j.verifiedSha256] < 2)
                continue;
            if (index == 3 && r.updateStatus != "Update available")
                continue;
            ids->push_back(j.id);
            bytes += j.completedBytes;
            rows.push_back({j.fileName,
                            index == 1               ? "Missing"
                            : index == 2             ? j.verifiedSha256.substr(0, 12)
                            : index == 4             ? redactLog(j.lastError)
                            : r.updateStatus.empty() ? "Completed"
                                                     : r.updateStatus,
                            j.collection});
        }
        summary.accessibleName = std::to_string(ids->size()) + " downloads  •  " + mib(bytes);
        list.setRows(std::move(rows));
        if (!ids->empty())
            list.selectRow(0);
        f.requestFrame();
    };
    refresh(0);
    listen(f, filter.changed, [refresh](Form &, auto i) { refresh(i); });
    f.submit = [&, ids] {
        if (list.selectedRow() >= ids->size())
            return f.fail("Select a file");
        auto &id = ids->at(list.selectedRow());
        auto &host = f.host;
        switch (action.currentIndex()) {
        case 0:
            host.categories.invoke([](auto &tree) { tree.selectId("all"); });
            host.queue.invoke([&](auto &panel) {
                panel.query.setText("");
                panel.extension.setText("");
                panel.refresh(host);
                for (std::size_t i = 0; i < panel.list.rowCount(); ++i)
                    if (panel.list.rowKey(i) == id) {
                        panel.list.selectRow(i);
                        break;
                    }
            });
            host.dock->setActivePanel("queue");
            break;
        case 1:
            host.engine.verifySha256(id);
            break;
        case 2: {
            auto result = host.engine.relocateFile(id, fromUtf8(path.text()));
            if (!result)
                return f.fail(result.error().message);
            break;
        }
        case 3:
            host.engine.checkForUpdate({id});
            break;
        case 4:
            host.engine.startJobs({id});
            break;
        }
        return true;
    };
    f.action("Continue");
}
} // namespace fractureget::dialogs
