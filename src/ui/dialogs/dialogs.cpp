// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "core/batch_generator.h"
#include "core/redacting_log.h"
#include "core/url_utils.h"
#include "platform/safe_open_and_scanner.h"
#include "ui/controls.h"
#include "ui/drop_zone_window.h"
#include "ui/panels.h"
#include "ui/workbench_window.h"
#include <nuski/core/fs.h>
#include <set>
#include <sstream>
namespace fractureget {
using namespace controls;
namespace {
using Host = WorkbenchWindow;
using Strings = std::vector<std::string>;
class Form final : public ModalDialog {
    EventLoop &loop_;
    EventLoop::TimerId timer_{};
    bool submitting_{};

  public:
    Host &host;
    std::function<bool()> submit;
    std::string key;
    Form(Host &w, std::string id, std::string title)
        : ModalDialog(title), loop_(w.app.loop()), host(w), key("dialog." + id) {
        semanticId = key;
        preferred.width = 670;
        button(buttonBar, key + ".cancel", "Cancel", [this] { reject(); });
    }
    ~Form() override { stop(); }
    void stop() {
        if (timer_)
            loop_.cancelTimer(std::exchange(timer_, 0));
    }
    void onDismiss(UiContext &c) override {
        stop();
        ModalDialog::onDismiss(c);
    }
    void confirm() {
        if (submitting_ || !visible || host.top() != this)
            return;
        submitting_ = true;
        auto weak = WeakRef(*this);
        auto &apply = submit;
        bool done = apply && apply();
        weak.invoke([&](Form &form) {
            form.submitting_ = false;
            if (done && form.visible && form.host.top() == &form)
                form.accept();
        });
    }
    bool onKey(const KeyEvent &e, UiContext &c) override {
        if (e.key == Key::Return) {
            if (submit)
                confirm();
            return true;
        }
        return ModalDialog::onKey(e, c);
    }
    void action(std::string caption) {
        button(buttonBar, key + ".apply", caption, [this] { confirm(); }).variant =
            ButtonVariant::Primary;
    }
    bool fail(std::string msg) {
        host.notify(std::move(msg));
        return false;
    }
    FlexBox &field(Widget &parent, std::string id, std::string label) {
        auto &r = row(parent, key + "." + id + ".row");
        auto &l = child<Label>(r, key + "." + id + ".label", label);
        l.preferred.width = 170;
        l.flexShrink = 0;
        return r;
    }
    LineEdit &text(Widget &parent, std::string id, std::string label, std::string initial = {}) {
        return edit(field(parent, id, label), key + "." + id, label, initial);
    }
    CheckBox &check(Widget &parent, std::string id, std::string label, bool enabled = false) {
        return child<CheckBox>(parent, key + "." + id, label, enabled);
    }
    SpinBox &number(Widget &parent, std::string id, std::string label, double n, double min,
                    double max) {
        auto &box = child<SpinBox>(field(parent, id, label), key + "." + id, min, max, n);
        box.accessibleName = label;
        return box;
    }
    ComboBox &choice(Widget &parent, std::string id, std::string label, Strings items,
                     std::size_t i = 0) {
        auto &box = child<ComboBox>(field(parent, id, label), key + "." + id, items, i);
        box.accessibleName = label;
        box.flexGrow = 1;
        return box;
    }
    void picker(LineEdit &line, bool save = false) {
        button(*line.parent(), line.semanticId + ".browse", "Browse", [this, save, &line] {
            window::FileDialogOptions opts;
            opts.title = save ? "Save report" : "Choose download folder";
            auto done = [](LineEdit &target, std::optional<std::string> result) {
                if (result) {
                    target.setText(*result);
                    target.requestFrame();
                }
            };
            try {
                if (save)
                    (void)window::saveFileDialogAsync(host.fileWorkers(), host.app.loop(),
                                                      WeakRef(line), opts, done);
                else
                    (void)window::selectFolderDialogAsync(host.fileWorkers(), host.app.loop(),
                                                          WeakRef(line), opts, done);
            } catch (const std::length_error &) {
                host.notify("Too many pending file operations");
            }
        });
    }
    void countdown(bool power) {
        auto &remaining = child<Label>(body, key + ".remaining", "30 seconds remaining");
        auto now = loop_.now();
        timer_ = loop_.addTimer(
            250, true,
            [end = now + std::chrono::seconds(30), last = now, power, weak = WeakRef(*this),
             &remaining]() mutable {
                weak.invoke([&](Form &form) {
                    const auto current = form.loop_.now();
                    const auto elapsed = current - std::exchange(last, current);
                    if (!form.visible || form.host.top() != &form) {
                        end += elapsed;
                        return;
                    }
                    auto n = std::chrono::ceil<std::chrono::seconds>(end - current).count();
                    if (n > 0) {
                        remaining.accessibleName = std::to_string(n) + " seconds remaining";
                        remaining.requestFrame();
                        return;
                    }
                    form.stop();
                    if (form.host.headless) {
                        form.reject();
                        return;
                    }
                    if (power) {
                        if (!requestShutdown())
                            form.host.notify("Shutdown request failed");
                    } else
                        form.host.app.loop().quit();
                    form.reject();
                });
            });
    }
};
std::size_t index(const Strings &ids, const std::string &key) {
    auto it = std::find(ids.begin(), ids.end(), key);
    return it == ids.end() ? 0 : static_cast<std::size_t>(it - ids.begin());
}
void download(Form &f, const std::string &kind, std::string input) {
    auto &w = f.host;
    auto s = w.engine.settings();
    JobRecord initial;
    initial.url = input;
    initial.saveDir = s.defaultSaveDir;
    initial.targetSplits = s.defaultSplits;
    initial.categoryId = s.lastCategoryId;
    if (kind == "properties" && w.current())
        initial = w.current()->record;
    if (kind != "defaults")
        f.preferred.height = 500;
    auto &pages = tabs(f.body, f.key, {"Download", "Login & proxy", "Integrity & mirrors"},
                       kind != "defaults");
    auto &main = page(pages, 0);
    auto &auth = page(pages, 1);
    auto &extra = page(pages, 2);
    auto &url = f.text(main, "url", "URL", initial.url);
    auto &referer = f.text(main, "referer", "Referer", initial.referer);
    Strings ids{"cat/downloading"}, names{"Downloading"};
    if (w.snapshot)
        for (auto &cat : w.snapshot->categories)
            if (cat.id != "cat/downloading" && cat.id != "cat/deleted") {
                ids.push_back(cat.id);
                names.push_back(cat.name);
            }
    if (index(ids, initial.categoryId) == 0 && initial.categoryId != ids.front()) {
        ids.push_back(initial.categoryId);
        names.push_back(initial.categoryId);
    }
    auto &category = f.choice(main, "category", "Category", names, index(ids, initial.categoryId));
    auto &create = f.text(main, "create", "New subcategory");
    create.placeholder = "Optional folder name";
    auto &dest = f.text(main, "save", "Save to", initial.saveDir);
    f.picker(dest);
    auto &rename = f.text(main, "name", "Rename", initial.fileName);
    auto &splits = f.number(main, "splits", "Connections", initial.targetSplits, 1, 10);
    auto &mode = f.choice(main, "mode", "Start", {"Immediately", "Manual", "Scheduled"},
                          static_cast<std::size_t>(initial.startMode));
    auto &comment = f.text(main, "comment", "Comment", initial.comment);
    auto &login = f.text(auth, "login", "Login");
    auto &pass = f.text(auth, "password", "Password");
    pass.passwordMode = pass.sensitiveData = true;
    Strings proxies{""}, titles{"Direct"};
    for (auto &proxy : w.engine.proxies()) {
        proxies.push_back(proxy.id);
        titles.push_back(proxy.title);
    }
    auto &proxy = f.choice(auth, "proxy", "Proxy", titles, index(proxies, initial.proxyId));
    auto &multi = f.check(auth, "multi", "Multi-proxy", initial.multiProxy);
    auto &hash = f.text(extra, "hash", "Expected SHA-256", initial.expectedSha256);
    std::string lines;
    for (auto &m : initial.mirrors)
        lines += m.url + "\n";
    child<Label>(extra, f.key + ".hint", "Mirrors, one URL per line");
    auto &mirrors = child<TextEdit>(extra, f.key + ".mirrors", lines);
    mirrors.accessibleName = "Mirrors";
    mirrors.preferred.height = 170;
    if (kind == "defaults") {
        for (auto p :
             {url.parent(), referer.parent(), rename.parent(), mode.parent(), comment.parent()})
            p->visible = false;
        pages.parent()->children().front()->visible = false;
    }
    f.submit = [&, kind, ids, proxies, initial, created = CategoryId{}]() mutable {
        AddJobRequest req;
        req.url = url.text();
        req.referer = referer.text();
        req.saveDir = dest.text();
        req.fileName = rename.text();
        req.categoryId = ids.at(category.currentIndex());
        req.splits = static_cast<std::uint32_t>(splits.value());
        req.comment = comment.text();
        req.startMode = static_cast<StartMode>(mode.currentIndex());
        req.proxyId = proxies.at(proxy.currentIndex());
        req.multiProxy = multi.states.checked;
        req.expectedSha256 = hash.text();
        req.loginUser = login.text();
        req.loginPassword = pass.text();
        req.userAgent = initial.userAgent;
        req.cookies = initial.sessionCookies;
        req.downloadSubdirs = initial.downloadSubdirs;
        req.createLocalSubdirs = initial.createLocalSubdirs;
        req.fromBrowser = initial.fromBrowser;
        if (kind != "defaults" && !downloadUrl(req.url))
            return f.fail("Enter a valid download URL");
        if (!req.expectedSha256.empty() &&
            (req.expectedSha256.size() != 64 ||
             lower(req.expectedSha256).find_first_not_of("abcdef0123456789") != std::string::npos))
            return f.fail("Expected 64 hexadecimal digits");
        std::istringstream stream(mirrors.text());
        for (std::string line; stream >> line;) {
            if (!downloadUrl(line))
                return f.fail("Invalid mirror URL");
            req.mirrorUrls.push_back(line);
        }
        if (!created.empty())
            req.categoryId = created;
        else if (!create.text().empty()) {
            auto result = w.engine.createCategory(req.categoryId, create.text(), req.saveDir);
            if (!result)
                return f.fail(result.error().message);
            req.categoryId = created = result.value();
            create.readOnly = true;
        }
        if (kind == "defaults") {
            auto next = w.engine.settings();
            next.defaultSaveDir = req.saveDir;
            next.defaultSplits = req.splits;
            next.lastCategoryId = req.categoryId;
            w.engine.updateSettings(next);
            return true;
        }
        if (kind == "properties") {
            auto result = w.engine.updateJobProperties(initial.id, req);
            return (result && result.value()) ||
                   f.fail(result ? "No changes saved" : result.error().message);
        }
        auto result = w.engine.addJob(req);
        return result.ok() || f.fail(result.error().message);
    };
    f.action(kind == "new" ? "Add download" : "Save");
}
bool batchAdd(Form &f, const Strings &urls) {
    if (urls.empty())
        return f.fail("Choose at least one link");
    std::vector<AddJobRequest> items;
    auto s = f.host.engine.settings();
    for (auto &url : urls) {
        if (!downloadUrl(url))
            return f.fail("Invalid download URL");
        AddJobRequest req;
        req.url = url;
        req.saveDir = s.defaultSaveDir;
        req.splits = s.defaultSplits;
        req.categoryId = s.lastCategoryId;
        items.push_back(std::move(req));
    }
    auto result = f.host.engine.addBatchJobs(items);
    return result.ok() || f.fail(result.error().message);
}
void batch(Form &f) {
    auto &pattern = f.text(f.body, "pattern", "Wildcard URL");
    pattern.placeholder = "https://example.org/file-(*).zip";
    auto &from = f.text(f.body, "first", "First", "01");
    auto &to = f.text(f.body, "last", "Last", "10");
    auto &preview = table(f.body, f.key + ".preview", "Preview", {{"url", "Preview", 580}});
    preview.preferred.height = 205;
    for (auto p : {&pattern, &from, &to})
        listen(f, p->changed, [&](Form &, auto) {
            auto urls = BatchGenerator::expand(pattern.text(), from.text(), to.text(), 50);
            std::vector<Strings> rows;
            if (urls)
                for (auto &url : urls.value())
                    rows.push_back({redactLog(url)});
            else
                rows.push_back({urls.error().message});
            preview.setRows(std::move(rows));
            preview.requestFrame();
        });
    f.submit = [&] {
        auto urls = BatchGenerator::expand(pattern.text(), from.text(), to.text());
        return urls ? batchAdd(f, urls.value()) : f.fail(urls.error().message);
    };
    f.action("Add batch");
}
void links(Form &f, std::string input) {
    auto &html = child<TextEdit>(f.body, "links.html", input);
    html.preferred.height = 86;
    html.placeholder = html.accessibleName = "Paste HTML or links";
    auto &host = f.text(f.body, "host", "Host");
    auto &ext = f.text(f.body, "ext", "Extension");
    auto &commands = row(f.body, "links.mark");
    auto &list = table(f.body, "links.list", "Links", {{"url", "URL", 580}});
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
    auto refresh = [&, urls, indices] {
        list.clearSelection();
        urls->clear();
        indices->clear();
        auto extension = lower(ext.text());
        if (extension.starts_with('.'))
            extension.erase(0, 1);
        const auto filter = lower(host.text());
        for (auto &item : extractLinks(html.text())) {
            auto url = downloadUrl(item);
            if (url && url->host.find(filter) != std::string::npos &&
                (extension.empty() || extension == urlExtension(item))) {
                indices->emplace(item, urls->size());
                urls->push_back(item);
            }
        }
        list.setVirtualModel(urls->size(), [urls](auto i, auto) {
            return i < urls->size() ? redactLog((*urls)[i]) : std::string{};
        });
        list.requestFrame();
    };
    for (LineEdit *p : std::array<LineEdit *, 3>{&html, &host, &ext})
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
    f.submit = [&, urls] {
        Strings chosen;
        for (std::size_t i = 0; i < urls->size(); ++i)
            if (list.isRowSelected(i))
                chosen.push_back((*urls)[i]);
        return batchAdd(f, chosen);
    };
    f.action("Download");
}
LineEdit &passwordField(Form &f, Widget &page, std::string key) {
    auto &password = f.text(page, key, "Password");
    password.placeholder = "Leave blank to keep the saved password";
    password.passwordMode = password.sensitiveData = true;
    return password;
}
void savePassword(IDownloadEngine &engine, std::string &ref, const LineEdit &field) {
    if (field.text().empty())
        return;
    if (ref.empty())
        ref = core::uuidV4();
    engine.storeSecret(ref, field.text());
}

void options(Form &f) {
    f.preferred.width = 896;
    f.preferred.height = 580;
    auto &pages = tabs(f.body, f.key,
                       {"General", "Network", "Proxy", "Protocol", "Monitor", "Graph", "Files",
                        "Schedule", "Sites", "Appearance"},
                       true);
    auto s = f.host.engine.settings();
    auto &start =
        f.check(page(pages, 0), "start", "Start downloads on launch", s.autoStartOnLaunch);
    auto &minimize =
        f.check(page(pages, 0), "minimize", "Minimize to the tray on close", s.minimizeOnClose);
    auto &backup = f.check(page(pages, 0), "backup", "Daily database backup", s.dailyAutoBackup);
    auto &jobs = f.number(page(pages, 1), "jobs", "Concurrent jobs", s.maxSimultaneousJobs, 1, 100);
    auto &timeout =
        f.number(page(pages, 1), "timeout", "Connection timeout", s.connectTimeoutSec, 1, 600);
    auto &retries = f.number(page(pages, 1), "retry", "Maximum retries", s.maxRetries, 0, 500);
    auto &proxyPage = page(pages, 2);
    auto proxies = f.host.engine.proxies();
    Strings proxyNames{"New proxy"};
    for (const auto &p : proxies)
        proxyNames.push_back(p.title.empty() ? p.host : p.title);
    auto &profile = f.choice(proxyPage, "profile", "Profile", proxyNames);
    auto &proxyTitle = f.text(proxyPage, "proxyTitle", "Name");
    auto &proxy = f.text(proxyPage, "proxy", "Proxy host");
    auto &port = f.number(proxyPage, "port", "Port", 8080, 1, 65535);
    auto &type = f.choice(
        proxyPage, "type", "Protocol",
        {"Direct", "HTTP", "SOCKS4a", "SOCKS5", "FTP user@host", "FTP OPEN", "FTP SITE"}, 1);
    auto &proxyUser = f.text(proxyPage, "proxyUser", "Username");
    auto &proxyPassword = passwordField(f, proxyPage, "proxyPassword");
    auto &removeProxy = f.check(proxyPage, "removeProxy", "Remove selected proxy");
    listen(f, profile.changed, [&, proxies](Form &, std::size_t i) {
        const auto &p = i ? proxies.at(i - 1) : ProxyProfile{};
        proxyTitle.setText(p.title);
        proxy.setText(p.host);
        port.setValue(i ? p.port : 8080);
        type.select(i ? static_cast<std::size_t>(p.type) : 1);
        proxyUser.setText(p.username);
        proxyPassword.setText("");
        removeProxy.setChecked(false);
    });
    auto &agent = f.text(page(pages, 3), "agent", "User agent", s.userAgent);
    auto &referer = f.check(page(pages, 3), "referer", "Send referer", s.sendReferer);
    auto &cookies = f.check(page(pages, 3), "cookies", "Enable cookies", s.enableCookies);
    auto &clip = f.check(page(pages, 4), "clip", "Monitor clipboard", s.monitorClipboard);
    auto &ext = f.text(page(pages, 4), "ext", "Extensions", s.monitoredExtensions);
    auto &scale =
        f.number(page(pages, 5), "scale", "Graph scale (KiB/s)", s.graphScaleKbps, 1, 10000000);
    auto &block = f.number(page(pages, 5), "block", "Block size (KiB)", s.blockMapSizeKb, 1, 65536);
    auto &log =
        f.check(page(pages, 5), "logs", "Write a log for each file", s.writeIndividualLogFile);
    auto &folder = f.text(page(pages, 6), "folder", "Default folder", s.defaultSaveDir);
    f.picker(folder);
    auto &scan = f.check(page(pages, 6), "scan", "Scan completed files", s.virusScanEnabled);
    auto &autoOpen = f.check(page(pages, 6), "autoOpen", "Open allowed documents after completion",
                             s.autoOpenCompleted);
    auto &program = f.text(page(pages, 6), "program", "Scanner executable", s.virusScannerPath);
    auto &args = f.text(page(pages, 6), "args", "Scanner arguments", s.virusScannerArgs);
    auto &scanExt = f.text(page(pages, 6), "scanExt", "Scan extensions", s.virusScanExtensions);
    auto &openExt = f.text(page(pages, 6), "openExt", "Open extensions", s.autoOpenExtensions);
    auto &schedule = f.check(page(pages, 7), "schedule", "Enable schedule", s.schedule.enabled);
    auto &hour = f.number(page(pages, 7), "hour", "Start hour", s.schedule.startHour, 0, 23);
    auto &minute =
        f.number(page(pages, 7), "minute", "Start minute", s.schedule.startMinute, 0, 59);
    auto &sites = page(pages, 8);
    auto limits = f.host.engine.siteLimits();
    auto logins = f.host.engine.logins();
    Strings hosts{"New site"}, accounts{"New login"};
    for (const auto &entry : limits)
        hosts.push_back(entry.host);
    for (const auto &entry : logins)
        accounts.push_back(entry.urlMask + " (" + entry.username + ")");
    auto &siteChoice = f.choice(sites, "siteChoice", "Site", hosts);
    auto &site = f.text(sites, "site", "Host");
    auto &limit = f.number(sites, "limit", "Connection limit", 0, 0, 256);
    auto &flags = row(sites, "site.flags");
    auto &single = f.check(flags, "single", "One connection per file");
    auto &removeSite = f.check(flags, "removeSite", "Remove selected site");
    single.flexGrow = removeSite.flexGrow = 1;
    auto &loginChoice = f.choice(sites, "loginChoice", "Login", accounts);
    auto &mask = f.text(sites, "mask", "URL mask");
    mask.placeholder = "Defaults to the site host";
    auto &user = f.text(sites, "user", "Login name");
    auto &password = passwordField(f, sites, "password");
    auto &removeLogin = f.check(sites, "removeLogin", "Remove selected login");
    listen(f, siteChoice.changed, [&, limits](Form &, std::size_t i) {
        const auto &entry = i ? limits.at(i - 1) : SiteLimitRule{};
        site.setText(entry.host);
        limit.setValue(entry.maxConnections);
        single.setChecked(entry.oneConnectionPerFile);
        removeSite.setChecked(false);
    });
    listen(f, loginChoice.changed, [&, logins](Form &, std::size_t i) {
        const auto &entry = i ? logins.at(i - 1) : LoginRule{};
        mask.setText(entry.urlMask);
        user.setText(entry.username);
        password.setText("");
        removeLogin.setChecked(false);
    });
    static const Strings modeKeys{"system", "light", "dark"};
    static const Strings lightKeys{"daylight", "paper", "sage", "amber", "native"};
    static const Strings darkKeys{"midnight", "graphite", "nord", "solarized_dark", "native"};
    static const Strings accentKeys{"default", "system", "blue", "teal",
                                    "emerald", "amber",  "coral", "violet"};
    static const Strings interfaceKeys{"standard", "sculpted", "flat",
                                       "minimal",  "high_contrast", "desktop"};
    static const Strings buttonKeys{"classic", "modern_flat", "soft",   "pill",
                                    "square",  "outline",     "compact"};
    static const Strings densityKeys{"compact", "standard", "comfortable"};
    auto &appearance = page(pages, 9);
    auto &theme = f.choice(appearance, "theme", "Color mode",
                           {"Auto (Follow system)", "Light", "Dark"},
                           index(modeKeys, s.themeMode));
    auto &lightTheme = f.choice(appearance, "lightTheme", "Light theme",
                                {"Daylight", "Paper", "Sage", "Amber", "System native"},
                                index(lightKeys, s.lightTheme));
    auto &darkTheme = f.choice(appearance, "darkTheme", "Dark theme",
                               {"Midnight", "Graphite", "Nord", "Solarized Dark", "System native"},
                               index(darkKeys, s.darkTheme));
    auto &accent = f.choice(appearance, "accent", "Accent color",
                            {"Theme default", "System accent", "Blue", "Teal", "Emerald", "Amber",
                             "Coral", "Violet"},
                            index(accentKeys, s.accentColor));
    auto &interfaceStyle = f.choice(appearance, "interfaceStyle", "Interface style",
                                    {"Standard", "Sculpted", "Flat", "Minimal", "High contrast",
                                     "Desktop"},
                                    index(interfaceKeys, s.interfaceStyle));
    auto &buttonStyle = f.choice(appearance, "buttonStyle", "Button style",
                                 {"Classic", "Modern flat", "Soft", "Pill", "Square", "Outline",
                                  "Compact"},
                                 index(buttonKeys, s.buttonStyle));
    auto &density = f.choice(appearance, "density", "UI density",
                             {"Compact", "Standard", "Comfortable"},
                             index(densityKeys, s.uiDensity));
    auto &appearanceGrid = child<GridBox>(appearance, f.key + ".appearance.grid",
                                          std::vector<GridTrack>(2, GridTrack::fr()), 8.f);
    auto &compact = f.check(appearanceGrid, "compact", "Classic compact chrome", s.compactDesktop);
    auto &toolbar = f.check(appearanceGrid, "text", "Show toolbar text", s.showToolbarText);
    auto &gridLines = f.check(appearanceGrid, "gridLines", "Show queue grid lines", s.showGridLines);
    auto &exactBytes =
        f.check(appearanceGrid, "exactBytes", "Display sizes in exact bytes", s.displaySizeInBytes);
    auto &dropZone = f.check(appearanceGrid, "dropZone", "Show floating drop zone", s.showDropZone);
    auto &dropGraph = f.check(appearanceGrid, "dropGraph", "Show speed graph in drop zone",
                              s.showGraphInDropZone);
    auto &sound = f.check(appearanceGrid, "sound", "Play sounds", s.enableSounds);
    auto &notify = f.check(appearanceGrid, "notify", "Completion notifications",
                           s.showCompletionNotification);
    auto appearanceDraft = [&] {
        auto draft = f.host.engine.settings();
        draft.themeMode = modeKeys.at(theme.currentIndex());
        draft.lightTheme = lightKeys.at(lightTheme.currentIndex());
        draft.darkTheme = darkKeys.at(darkTheme.currentIndex());
        draft.accentColor = accentKeys.at(accent.currentIndex());
        draft.interfaceStyle = interfaceKeys.at(interfaceStyle.currentIndex());
        draft.buttonStyle = buttonKeys.at(buttonStyle.currentIndex());
        draft.uiDensity = densityKeys.at(density.currentIndex());
        draft.compactDesktop = compact.states.checked;
        draft.showToolbarText = toolbar.states.checked;
        draft.showGridLines = gridLines.states.checked;
        draft.displaySizeInBytes = exactBytes.states.checked;
        draft.showDropZone = dropZone.states.checked;
        draft.showGraphInDropZone = dropGraph.states.checked;
        draft.enableSounds = sound.states.checked;
        draft.showCompletionNotification = notify.states.checked;
        return draft;
    };
    auto previewAppearance = [appearanceDraft](Form &form, auto) {
        form.host.applyAppearance(appearanceDraft(), true);
    };
    for (auto *box : {&theme, &lightTheme, &darkTheme, &accent, &interfaceStyle, &buttonStyle,
                      &density})
        listen(f, box->changed, previewAppearance);
    for (auto *box : {&compact, &toolbar, &gridLines, &exactBytes, &dropZone, &dropGraph, &sound,
                      &notify})
        listen(f, box->toggled, previewAppearance);
    listen(f, f.finished, [](Form &form, bool accepted) {
        if (!accepted)
            form.host.applySettings();
    });
    f.submit = [&, proxies, limits, logins, appearanceDraft,
                dropZoneInitiallyShown = s.showDropZone]() mutable {
        auto &engine = f.host.engine;
        auto settings = appearanceDraft();
        settings.autoStartOnLaunch = start.states.checked;
        settings.minimizeOnClose = minimize.states.checked;
        settings.dailyAutoBackup = backup.states.checked;
        settings.maxSimultaneousJobs = static_cast<std::uint32_t>(jobs.value());
        settings.connectTimeoutSec = static_cast<std::uint32_t>(timeout.value());
        settings.maxRetries = static_cast<std::uint32_t>(retries.value());
        settings.userAgent = agent.text();
        settings.sendReferer = referer.states.checked;
        settings.enableCookies = cookies.states.checked;
        settings.monitorClipboard = clip.states.checked;
        settings.monitoredExtensions = ext.text();
        settings.graphScaleKbps = static_cast<std::uint32_t>(scale.value());
        settings.blockMapSizeKb = static_cast<std::uint32_t>(block.value());
        settings.writeIndividualLogFile = log.states.checked;
        settings.defaultSaveDir = folder.text();
        settings.virusScannerPath = program.text();
        settings.virusScannerArgs = args.text();
        settings.virusScanEnabled = scan.states.checked;
        settings.virusScanExtensions = scanExt.text();
        settings.autoOpenExtensions = openExt.text();
        settings.autoOpenCompleted = autoOpen.states.checked;
        if (settings.virusScanEnabled && !VirusScanner::allowedProgram(fromUtf8(program.text())))
            return f.fail("Choose a native scanner executable");
        if (settings.virusScanEnabled &&
            !VirusScanner::arguments(settings.virusScannerArgs,
                                     fromUtf8(settings.virusScannerPath)))
            return f.fail("Use {file} once as a separate scanner argument");
        settings.schedule.enabled = schedule.states.checked;
        settings.schedule.startHour = static_cast<std::uint8_t>(hour.value());
        settings.schedule.startMinute = static_cast<std::uint8_t>(minute.value());
        const auto pi = profile.currentIndex();
        const auto si = siteChoice.currentIndex();
        const auto li = loginChoice.currentIndex();
        const auto host = lower(site.text());
        const auto loginMask = mask.text().empty() ? host : mask.text();
        const bool editProxy = pi || !proxy.text().empty() || !proxyTitle.text().empty() ||
                               !proxyUser.text().empty() || !proxyPassword.text().empty();
        const bool editLogin =
            li || !user.text().empty() || !password.text().empty() || !mask.text().empty();
        if ((removeProxy.states.checked && !pi) || (removeSite.states.checked && !si) ||
            (removeLogin.states.checked && !li))
            return f.fail("Select an entry to remove");
        if (editProxy && !removeProxy.states.checked && proxy.text().empty() && type.currentIndex())
            return f.fail("Enter a proxy host");
        if (si && !removeSite.states.checked && host.empty())
            return f.fail("Enter a site host");
        if (editLogin && !removeLogin.states.checked && (loginMask.empty() || user.text().empty()))
            return f.fail("Enter a login name and URL mask or host");

        if (editProxy) {
            if (removeProxy.states.checked)
                proxies.erase(proxies.begin() + static_cast<std::ptrdiff_t>(pi - 1));
            else {
                if (!pi) {
                    proxies.emplace_back();
                    proxies.back().id = core::uuidV4();
                }
                auto &p = pi ? proxies.at(pi - 1) : proxies.back();
                if (lower(p.host) != lower(proxy.text()))
                    p.credentialRef.clear();
                p.host = proxy.text();
                p.title = proxyTitle.text().empty() ? p.host : proxyTitle.text();
                p.port = static_cast<std::uint16_t>(port.value());
                p.type = static_cast<ProxyType>(type.currentIndex());
                p.username = proxyUser.text();
                savePassword(engine, p.credentialRef, proxyPassword);
                p.authenticate = !p.username.empty() || !p.credentialRef.empty();
            }
            engine.saveProxies(std::move(proxies));
        }
        if (si || !host.empty()) {
            const auto old = si ? lower(limits.at(si - 1).host) : host;
            SiteLimitRule entry;
            for (const auto &item : limits)
                if (lower(item.host) == old) {
                    entry = item;
                    break;
                }
            std::erase_if(limits, [&](const auto &item) {
                auto key = lower(item.host);
                return key == old || (!removeSite.states.checked && key == host);
            });
            if (!removeSite.states.checked) {
                if (old != host)
                    entry.credentialRef.clear();
                entry.host = host;
                entry.maxConnections = static_cast<std::uint32_t>(limit.value());
                entry.oneConnectionPerFile = single.states.checked;
                limits.push_back(std::move(entry));
            }
            engine.saveSiteLimits(std::move(limits));
        }
        if (editLogin) {
            if (removeLogin.states.checked)
                logins.erase(logins.begin() + static_cast<std::ptrdiff_t>(li - 1));
            else {
                if (!li)
                    logins.push_back({core::uuidV4(), {}, {}, {}});
                auto &entry = li ? logins.at(li - 1) : logins.back();
                if (entry.urlMask != loginMask)
                    entry.credentialRef.clear();
                entry.urlMask = loginMask;
                entry.username = user.text();
                savePassword(engine, entry.credentialRef, password);
            }
            engine.saveLogins(std::move(logins));
        }
        engine.updateSettings(settings);
        f.host.applySettings();
        if (settings.showDropZone != dropZoneInitiallyShown) {
            if (settings.showDropZone) {
                f.host.showDropZone();
            } else if (auto handle = f.host.dropZone(); f.host.app.session(handle)) {
                f.host.app.loop().post(WeakRef(f.host), [handle](auto &window) {
                    window.app.close(handle);
                });
            }
        }
        return true;
    };
    f.action("Save");
}

void columns(Form &f, bool toolbar) {
    auto &grid =
        child<GridBox>(f.body, f.key + ".grid", std::vector<GridTrack>(3, GridTrack::fr()), 8.f);
    std::vector<CheckBox *> checks;
    if (toolbar) {
        auto bar = f.host.find("main.toolbar");
        if (!bar)
            return;
        for (auto &item : bar->children())
            checks.push_back(
                &f.check(grid, std::to_string(checks.size()), item->accessibleName, item->visible));
        f.submit = [&, checks, bar] {
            if (std::none_of(checks.begin(), checks.end(),
                             [](auto b) { return b->states.checked; }))
                return f.fail("Keep at least one action");
            for (std::size_t i = 0; i < checks.size(); ++i)
                bar->children()[i]->visible = checks[i]->states.checked;
            f.host.saveLayout();
            return true;
        };
    } else
        f.host.queue.invoke([&](auto &q) {
            for (auto &c : q.list.columns())
                checks.push_back(&f.check(grid, c.key, c.title, c.visible));
            f.submit = [&, checks] {
                if (std::none_of(checks.begin(), checks.end(),
                                 [](auto b) { return b->states.checked; }))
                    return f.fail("Keep at least one column");
                f.host.queue.invoke([&](auto &panel) {
                    auto state = panel.list.saveColumnState();
                    for (std::size_t i = 0; i < state.size() && i < checks.size(); ++i)
                        state[i].visible = checks[i]->states.checked;
                    panel.list.restoreColumnState(state);
                });
                f.host.saveLayout();
                return true;
            };
        });
    f.action("Apply");
}
void organizer(Form &f, bool rules, std::string input) {
    auto &engine = f.host.engine;
    auto all = engine.rules();
    auto fav = engine.favorites();
    Strings labels{"New entry"};
    if (rules) {
        for (auto &item : all)
            labels.push_back(item.name);
    } else
        for (auto &item : fav)
            labels.push_back(item.name);
    auto &selected = f.choice(f.body, "choose", "Edit", labels);
    auto &name = f.text(f.body, "name", "Name");
    auto &host = f.text(f.body, "host", rules ? "Host pattern" : "URL", rules ? "" : input);
    auto &pattern = f.text(f.body, "pattern", rules ? "Extensions" : "Folder");
    auto &target = f.text(f.body, "target", rules ? "Category ID" : "Username");
    auto &remove = f.check(f.body, "remove", "Remove selected entry");
    listen(f, selected.changed, [&, all, fav, rules](Form &, std::size_t i) {
        name.setText(i ? (rules ? all.at(i - 1).name : fav.at(i - 1).name) : "");
        host.setText(i ? (rules ? all.at(i - 1).hostPattern : fav.at(i - 1).url) : "");
        pattern.setText(i ? (rules ? all.at(i - 1).extensionPattern : fav.at(i - 1).folder) : "");
        target.setText(i ? (rules ? all.at(i - 1).targetCategoryId : fav.at(i - 1).username) : "");
        remove.setChecked(false);
    });
    f.submit = [&, all, fav, rules]() mutable {
        auto i = selected.currentIndex();
        if (!remove.states.checked && name.text().empty())
            return f.fail("Enter a name");
        if (remove.states.checked && !i)
            return f.fail("Select an entry");
        if (rules) {
            if (!i) {
                all.emplace_back();
                i = all.size();
                all.back().id = core::uuidV4();
            }
            auto &r = all.at(i - 1);
            r.name = name.text();
            r.hostPattern = host.text();
            r.extensionPattern = pattern.text();
            r.targetCategoryId = target.text();
            if (remove.states.checked)
                all.erase(all.begin() + static_cast<std::ptrdiff_t>(i - 1));
            engine.saveRules(std::move(all));
        } else {
            auto url = downloadUrl(host.text());
            if (!url && !remove.states.checked)
                return f.fail("Enter a valid URL");
            if (!i) {
                fav.emplace_back();
                i = fav.size();
                fav.back().id = core::uuidV4();
            }
            if (remove.states.checked)
                fav.erase(fav.begin() + static_cast<std::ptrdiff_t>(i - 1));
            else {
                auto &item = fav.at(i - 1);
                item.name = name.text();
                item.url = url->toString();
                item.folder = pattern.text();
                item.username = target.text();
            }
            engine.saveFavorites(std::move(fav));
        }
        return true;
    };
    f.action("Save");
}
void other(Form &f, const std::string &id, std::string input) {
    auto &w = f.host;
    auto ids = w.selection();
    auto category = w.category;
    if (id == "category" || id == "createCategory" || id == "removeCategory") {
        CategoryRecord record;
        if (w.snapshot)
            for (auto &c : w.snapshot->categories)
                if (c.id == category)
                    record = c;
        if (id == "removeCategory") {
            child<Label>(f.body, "remove.confirm", "Delete the selected category?");
            f.submit = [&, category] {
                auto r = w.engine.deleteCategory(category);
                return (r && r.value()) || f.fail("Cannot remove this category");
            };
            f.action("Delete");
            return;
        }
        auto &name = f.text(f.body, "name", "Category name", id == "category" ? record.name : "");
        auto &dest = f.text(f.body, "dest", "Save to", record.defaultDir);
        f.picker(dest);
        auto &sub = f.check(f.body, "sub", "Update subfolders");
        auto &move = f.check(f.body, "move", "Move local files");
        sub.visible = move.visible = id == "category";
        f.submit = [&, id, category, record]() mutable {
            if (name.text().empty())
                return f.fail("Enter a category name");
            if (id == "createCategory")
                return w.engine
                           .createCategory((category == "all" || category == "cat/deleted")
                                               ? "cat/completed"
                                               : category,
                                           name.text(), dest.text())
                           .ok() ||
                       f.fail("Cannot create category");
            record.name = name.text();
            record.defaultDir = dest.text();
            auto r = w.engine.updateCategory(record, sub.states.checked, move.states.checked);
            return (r && r.value()) || f.fail("Cannot save category");
        };
        f.action("Save");
    } else if (id == "delete") {
        child<Label>(f.body, "delete.count",
                     std::to_string(ids.size()) + (category == "cat/deleted"
                                                       ? " downloads will be permanently removed"
                                                       : " downloads will move to Deleted"));
        auto &local = f.check(f.body, "local", "Delete local files");
        auto &partial = f.check(f.body, "partial", "Delete incomplete files");
        f.submit = [&, ids, category] {
            w.engine.deleteJobs(ids, category == "cat/deleted", local.states.checked,
                                partial.states.checked);
            return true;
        };
        f.action("Delete");
    } else if (id == "duplicate") {
        child<Label>(f.body, "duplicate.message",
                     "This URL is already in the queue. Download again?");
        f.submit = [&, input] {
            if (!input.empty())
                w.engine.downloadAgain({input});
            return true;
        };
        f.action("Download again");
    } else if (id == "find") {
        auto &search = f.text(f.body, "query", "Find");
        auto &ext = f.text(f.body, "ext", "Extension");
        f.submit = [&] {
            w.queue.invoke([&](auto &panel) {
                panel.query.setText(search.text());
                panel.extension.setText(ext.text());
                panel.refresh(w);
            });
            w.dock->setActivePanel("queue");
            return true;
        };
        f.action("Filter");
    } else if (id == "exportHtml" || id == "exportLog") {
        auto &path = f.text(f.body, "path", "Save report");
        f.picker(path, true);
        auto &sub = f.check(f.body, "include", "Include subcategories", true);
        sub.visible = id == "exportHtml";
        f.submit = [&, category, id, ids] {
            if (path.text().empty() || (ids.empty() && id == "exportLog"))
                return f.fail("Select a file and a download");
            auto file = fromUtf8(path.text());
            auto r = id == "exportHtml"
                         ? w.engine.exportHtmlReport(file, category, sub.states.checked)
                         : w.engine.exportJobLog(ids.front(), file);
            return (r && r.value()) || f.fail("Export failed");
        };
        f.action("Export");
    } else if (id == "recent") {
        auto &list = table(f.body, "recent.list", "Recent downloads",
                           {{"file", "File", 380}, {"completed", "Completed", 180}});
        list.preferred.height = 280;
        std::vector<std::pair<std::int64_t, std::string>> recent;
        if (w.snapshot)
            for (auto &j : w.snapshot->jobs)
                if (j.record.status == JobStatus::Completed)
                    recent.emplace_back(j.record.completedEpochSec, j.record.fileName);
        std::sort(recent.rbegin(), recent.rend());
        std::vector<Strings> rows;
        for (auto &[time, name] : recent) {
            rows.push_back({name, std::to_string(time)});
            if (rows.size() == 100)
                break;
        }
        list.setRows(std::move(rows));
    } else if (id == "shutdown" || id == "exit")
        f.countdown(id == "shutdown");
    else if (id == "browser") {
        child<Label>(f.body, "browser.status", w.browserStatus).wordWrap = true;
        f.submit = [&] {
            if (!w.installBrowser)
                return f.fail("No browser installer is configured");
            w.installBrowser();
            return true;
        };
        f.action("Install");
    } else if (id == "about") {
        child<Label>(f.body, "about.owner", "FractureGet © 2026 Cyber System Technologies LLC");
        child<Label>(f.body, "about.license",
                     "License — GPL-3.0-only OR LicenseRef-Nuski-Commercial");
        child<Label>(
            f.body, "about.unicode",
            "Unicode License v3 (Unicode-3.0)\nCopyright © 2004-2025 Unicode, Inc. All rights "
            "reserved.\nSee LICENSES/Unicode-3.0.txt.")
            .wordWrap = true;
    }
}
} // namespace
void WorkbenchWindow::dialog(std::string id) {
    if (!modalOpen())
        openDialog(std::move(id), std::exchange(input, {}));
}
void WorkbenchWindow::openDialog(std::string id, std::string seed) {
    static const std::map<std::string, std::string> titles{{"new", "New download"},
                                                           {"properties", "Download properties"},
                                                           {"defaults", "Download defaults"},
                                                           {"batch", "Batch download"},
                                                           {"links", "HTML link grabber"},
                                                           {"options", "Options"},
                                                           {"rules", "Download rules"},
                                                           {"columns", "Columns"},
                                                           {"toolbar", "Customize toolbar"},
                                                           {"createCategory", "New category"},
                                                           {"category", "Category properties"},
                                                           {"removeCategory", "Delete category"},
                                                           {"delete", "Confirm deletion"},
                                                           {"duplicate", "Duplicate URL"},
                                                           {"find", "Find and filter"},
                                                           {"exportHtml", "Export HTML"},
                                                           {"exportLog", "Export log"},
                                                           {"recent", "Recently downloaded files"},
                                                           {"shutdown", "Shut down computer"},
                                                           {"exit", "Exit FractureGet"},
                                                           {"browser", "Browser integration"},
                                                           {"about", "About FractureGet"},
                                                           {"favorites", "Organize favourites"}};
    if (!titles.contains(id))
        return;
    if ((id == "category" || id == "removeCategory") &&
        (category == "all" || !snapshot ||
         std::none_of(snapshot->categories.begin(), snapshot->categories.end(),
                      [&](const auto &c) { return c.id == category; }))) {
        notify("Select a category first");
        return;
    }
    if ((id == "properties" || id == "delete") && !current()) {
        notify("Select a download first");
        return;
    }
    auto form = std::make_unique<Form>(*this, id, titles.at(id));
    if (id == "new" || id == "properties" || id == "defaults")
        download(*form, id, seed);
    else if (id == "batch")
        batch(*form);
    else if (id == "links")
        links(*form, seed);
    else if (id == "options")
        options(*form);
    else if (id == "columns" || id == "toolbar")
        columns(*form, id == "toolbar");
    else if (id == "rules" || id == "favorites")
        organizer(*form, id == "rules", seed);
    else
        other(*form, id, seed);
    listen(*form, form->finished, [weak = WeakRef(*this)](Form &closed, bool) {
        // Finish OverlayStack focus restoration before installing the next layer.
        closed.host.app.loop().post(weak, [](auto &host) { host.presentPending(); });
    });
    identify(*form);
    // OverlayStack::close retires the layer with UiContext::destroyLater.
    push(std::move(form), ctx());
    requestFrame();
}
} // namespace fractureget
