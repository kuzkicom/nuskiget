// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "app/app_controller.h"
#include "app/cli.h"
#include "app/job_requests.h"
#include "engine/live_download_engine.h"
#include "ui/controls.h"
#include "ui/panels.h"
#include "ui/workbench_window.h"
#include <algorithm>
#include <array>
#include <fstream>
#include <future>
#include <iostream>
#include <nuski/core/fs.h>
#include <nuski/core/process.h>
#include <stdexcept>

namespace {
using namespace nuskiget;
using namespace nuski::core;
using namespace std::chrono_literals;
namespace fs = std::filesystem;
namespace ui = nuski::ui;

void require(bool ok, const std::string &message) {
    if (!ok)
        throw std::runtime_error(message);
}

using cli::utf8;

struct Scratch {
    fs::path dir;
    fs::path endpoint;
    Scratch() {
        const auto name = "ng-" + uuidV4().substr(0, 8);
        dir = fs::temp_directory_path() / name;
        endpoint = dir / "s.sock";
#ifndef _WIN32
        if (utf8(endpoint).size() >= 80) {
            dir = fs::path("/tmp") / name;
            endpoint = dir / "s.sock";
        }
        require(utf8(endpoint).size() < 80, "socket path too long");
#endif
        require(fs::create_directory(dir), "temporary directory");
#ifndef _WIN32
        fs::permissions(dir, fs::perms::owner_all);
#endif
    }
    ~Scratch() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

std::string run(const fs::path &binary, Arguments args, std::string input = {}, int expected = 0) {
    ProcessSpec spec;
    spec.executable = binary;
    spec.arguments = std::move(args);
    spec.stdinData = std::move(input);
    spec.timeoutMs = 15000;
    std::string error;
    auto output = Process::exec(spec, &error);
    require(output.has_value(), "launch: " + error);
    require(!output->timedOut && output->exitCode == expected,
            utf8(binary.filename()) + " exited " + std::to_string(output->exitCode) + " " +
                output->stderrData);
    return output->stdoutData;
}

template <class F> auto pump(nuski::EventLoop &loop, F operation) {
    auto result = std::async(std::launch::async, std::move(operation));
    while (result.wait_for(0ms) != std::future_status::ready)
        loop.runOnce(10);
    return result.get();
}

void checkReply(const std::string &text, bool accepted, const std::string &id) {
    auto result = JsonValue::parse(text);
    auto *object = result ? result->getIf<JsonValue::Object>() : nullptr;
    require(object && object->at("ok") == JsonValue(accepted) &&
                object->at("requestId") == JsonValue(id),
            "unexpected reply: " + text);
    if (!accepted)
        require(object->contains("error"), "missing rejection reason");
}

void cliParsing(const Scratch &temp) {
    auto list = temp.dir / "input.lst";
    std::ofstream(list) << "HTTPS://example.org/a.zip\n";
    auto options = cli::parse({"--import-list", utf8(list), utf8(temp.dir)});
    require(options.urls == std::vector<std::string>{"https://example.org/a.zip"} &&
                options.directory == utf8(temp.dir),
            "import destination");
    options = cli::parse({"--add-url", "HTTPS://example.org/a.zip", "https://example.org/b",
                          "ftp://example.org/c", "--save-dir", utf8(temp.dir)});
    require(options.urls == std::vector<std::string>{"https://example.org/a.zip",
                                                     "https://example.org/b",
                                                     "ftp://example.org/c"} &&
                options.directory == utf8(temp.dir),
            "multiple CLI URLs");
    options = cli::parse({"https://example.org/a", "HTTPS://example.org/b", utf8(temp.dir)});
    require(options.urls.size() == 2 && options.urls.back() == "https://example.org/b" &&
                options.directory == utf8(temp.dir),
            "positional URLs");
}

// Observe memory-only metadata before the live engine redacts it from snapshots.
class RecordingEngine final : public ForwardingEngine {
  public:
    using ForwardingEngine::ForwardingEngine;
    std::vector<AddJobRequest> received;
    Result<JobId> addJob(const AddJobRequest &job) override {
        received = {job};
        received.front().startMode = StartMode::Manual;
        return engine_.addJob(received.front());
    }
    Result<std::vector<JobId>> addBatchJobs(const std::vector<AddJobRequest> &jobs) override {
        received = jobs;
        for (auto &job : received)
            job.startMode = StartMode::Manual;
        return engine_.addBatchJobs(received);
    }
};

template <class T> T &control(WorkbenchWindow &host, const std::string &id) {
    auto *widget = host.top() ? dynamic_cast<T *>(host.top()->find(id)) : nullptr;
    require(widget, "missing dialog control " + id);
    return *widget;
}

void releaseWorkflow(const Scratch &temp) {
    struct FolderEngine : ForwardingEngine {
        using ForwardingEngine::ForwardingEngine;
        void browseSite(std::string url, std::string, std::string, BrowseCallback cb) override {
            SiteBrowseResult result;
            result.resolvedUrl = url;
            if (url.ends_with("/pub/")) {
                result.entries = {{"top.zip", url + "top.zip", false, 42, 0, {}},
                                  {"sub", url + "sub/", true, 0, 0, {}},
                                  {"unsafe", url + "..%2Funsafe", false, 5, 0, {}},
                                  {"other", "https://other.org/pub/a", false, 5, 0, {}}};
            } else {
                result.entries = {{"child", url + "child.bin", false, 12, 0, {}}};
            }
            cb(std::move(result));
        }
    };
    LiveDownloadEngine engine(temp.dir / "workflow");
    auto settings = engine.settings();
    settings.defaultSaveDir = utf8(temp.dir);
    engine.updateSettings(settings);
    engine.saveRules({{"archives", "Archives", true, "example.org", "zip", "cat/software"}});
    FolderEngine folders(engine);
    AppController controller(folders);
    nuski::HeadlessEventLoop loop;
    nuski::app::Application app(loop);
    auto *session = app.session(WorkbenchWindow::create(app, controller, true));
    require(session, "workflow session");
    auto &host = static_cast<WorkbenchWindow &>(session->root());
    auto add = [&](int choice) {
        host.input = "https://example.org/file.zip";
        host.dialog("new");
        auto &policy = control<ui::ComboBox>(host, "dialog.new.duplicate");
        require(policy.parent()->visible == (choice >= 0), "duplicate prompt");
        if (choice >= 0)
            policy.select(choice);
        control<ui::ComboBox>(host, "dialog.new.mode").select(1);
        control<ui::Button>(host, "dialog.new.apply").activate(host.ctx());
        require(!host.top(), "submit duplicate policy");
    };
    add(-1);
    auto view = engine.snapshot();
    require(view->jobs.size() == 1 && view->jobs.front().record.categoryId == "cat/software",
            "automatic category");
    add(0);
    require(engine.snapshot()->jobs.size() == 1, "skip duplicate");
    add(2);
    require(engine.snapshot()->jobs.size() == 2, "keep duplicate");
    host.addFolder("https://example.org/pub/", "", "");
    for (int i = 0; i < 5; ++i) {
        loop.advance(10ms);
        loop.runOnce();
    }
    auto &list = control<ui::TableView>(host, "plan.files");
    require(list.rowCount() == 2 && list.isRowSelected(0) && list.isRowSelected(1),
            "folder preview");
    control<ui::ComboBox>(host, "dialog.folderPlan.mode").select(1);
    control<ui::Button>(host, "dialog.folderPlan.apply").activate(host.ctx());
    view = engine.snapshot();
    require(!host.top() && view->jobs.size() == 4, "folder queue");
    require(std::ranges::any_of(view->jobs,
                                    [&](const auto &row) {
                                        return row.record.collection == "example.org" &&
                                               row.record.status == JobStatus::Paused &&
                                               row.record.fileName == "child.bin" &&
                                               row.record.saveDir == utf8(fs::canonical(temp.dir / "sub"));
                                    }),
            "nested downloads");
}

void confirmations(const Scratch &temp) {
    LiveDownloadEngine engine(temp.dir / "confirmed");
    RecordingEngine recording(engine);
    AppController controller(recording);
    std::optional<std::string> reply;
    nuski::HeadlessEventLoop loop;
    nuski::app::Application app(loop);
    auto *session = app.session(WorkbenchWindow::create(app, controller, true));
    require(session, "headless confirmation session");
    auto &host = static_cast<WorkbenchWindow &>(session->root());
    auto settings = engine.settings();
    settings.browserCaptureEnabled = false;
    settings.confirmBrowserAdd = true;
    settings.enableCookies = true;
    settings.sendReferer = true;
    settings.lightTheme = "paper";
    settings.darkTheme = "nord";
    settings.accentColor = "teal";
    settings.uiDensity = "comfortable";
    settings.interfaceStyle = "sculpted";
    settings.buttonStyle = "pill";
    settings.defaultSaveDir = utf8(temp.dir);
    engine.updateSettings(settings);
    IpcBridge::Request request;
    auto &message = request.message;
    message.action = nmhost::RequestAction::Enqueue;
    message.requestId = "browser";
    message.url = "https://example.org/file";
    message.userAgent = "ExampleAgent";
    message.referer = "https://example.org/index";
    message.includeCookies = true;
    message.cookies = "test=value";
    message.filename = "example.zip";
    auto dispatch = [&] {
        reply.reset();
        controller.dispatch(host, request, {IpcBridge::Clock::now() + 5s, [&](std::string error) {
                                                require(!reply, "double acknowledgement");
                                                reply = std::move(error);
                                            }});
    };
    auto click = [&](const char *id) { control<ui::Button>(host, id).activate(host.ctx()); };
    dispatch();
    require(reply && !reply->empty() && !host.top() && recording.received.empty(),
            "disabled capture");
    settings.browserCaptureEnabled = true;
    engine.updateSettings(settings);
    host.push(std::make_unique<ui::PopupMenu>(), host.ctx());
    dispatch();
    require(!reply && host.top() && host.top()->semanticId == "dialog.new",
            "confirmation over menu");
    click("dialog.new.cancel");
    require(reply && !reply->empty() && !host.top() && recording.received.empty(),
            "cancelled download");
    dispatch();
    require(control<ui::ComboBox>(host, "dialog.new.mode").open(host.ctx()), "open combo menu");
    loop.advance(5s);
    loop.runOnce();
    require(reply && !reply->empty() && !host.top() && recording.received.empty(),
            "timeout under menu");

    host.input = message.url;
    host.dialog("new");
    click("dialog.new.apply");
    require(recording.received.size() == 1 && !recording.received.front().fromBrowser &&
                recording.received.front().cookies.empty() &&
                recording.received.front().requestId.empty(),
            "metadata leaked to ordinary download");
    message.url += "2";
    dispatch();
    require(!reply, "early confirmation");
    control<ui::LineEdit>(host, "dialog.new.url").setText("https://elsewhere.example.org/");
    click("dialog.new.apply");
    require(!reply && engine.snapshot()->jobs.size() == 1, "headers attached to edited URL");
    control<ui::LineEdit>(host, "dialog.new.url").setText(message.url);
    control<ui::LineEdit>(host, "dialog.new.save").setText(utf8(temp.dir / "chosen"));
    click("dialog.new.apply");
    require(reply && reply->empty() && !host.top() && recording.received.size() == 1,
            "confirm download");
    const auto single = recording.received.front();
    require(engine.snapshot()->jobs.back().record.saveDir == utf8(temp.dir / "chosen"),
            "confirmed browser destination");
    require(single.fromBrowser && single.cookies == message.cookies &&
                single.userAgent == message.userAgent && single.referer == message.referer &&
                single.fileName == message.filename && single.requestId == message.requestId &&
                single.url == message.url,
            "browser metadata");
    dispatch();
    require(reply && reply->empty() && !host.top() && engine.snapshot()->jobs.size() == 2,
            "confirmed retry");

    settings.enableCookies = false;
    settings.sendReferer = false;
    engine.updateSettings(settings);
    message.requestId = "gated";
    message.url += "3";
    dispatch();
    click("dialog.new.apply");
    require(reply && reply->empty() && recording.received.front().cookies.empty() &&
                recording.received.front().referer.empty(),
            "browser privacy settings");
    settings.enableCookies = true;
    settings.sendReferer = true;
    engine.updateSettings(settings);
    message.includeCookies = false;
    require(jobRequests(request, settings).front().cookies.empty(), "cookie opt-in");
    message.includeCookies = true;
    message.action = nmhost::RequestAction::EnqueueLinks;
    for (std::size_t count : {1u, 2u}) {
        message.requestId = "links" + std::to_string(count);
        message.links = {{"https://EXAMPLE.org/a" + std::to_string(count), "First", "one.zip"}};
        if (count == 2)
            message.links.push_back({"https://example.org/b", "Second", "two.zip"});
        dispatch();
        auto &rows = control<ui::TableView>(host, "links.list");
        require(!reply && rows.rowCount() == count, "link grabber row count");
        for (std::size_t i = 0; i < count; ++i)
            require(rows.isRowSelected(i), "unselected browser link");
        click("dialog.links.apply");
        require(reply && reply->empty() && !host.top() && recording.received.size() == count,
                "first-click batch confirmation");
        for (std::size_t i = 0; i < count; ++i) {
            const auto &job = recording.received[i];
            const auto &link = message.links[i];
            require(job.fromBrowser && job.userAgent == message.userAgent &&
                        job.cookies == message.cookies && job.referer == message.referer &&
                        job.comment == link.title && job.fileName == link.filename &&
                        job.requestId == message.requestId + '\0' + std::to_string(i),
                    "link metadata");
        }
    }
    message.links.back().url = "https://another.example.org/b";
    auto mixed = jobRequests(request, settings);
    require(mixed.front().cookies.empty() && mixed.back().cookies.empty(),
            "mixed-origin cookie fanout");
}

void persistedRequests(const Scratch &temp) {
    LiveDownloadEngine engine(temp.dir / "confirmed");
    const auto settings = engine.settings();
    require(settings.lightTheme == "paper" && settings.darkTheme == "nord" &&
                settings.accentColor == "teal" && settings.uiDensity == "comfortable" &&
                settings.interfaceStyle == "sculpted" && settings.buttonStyle == "pill",
            "appearance settings survived catalog reload");
    auto snapshot = engine.snapshot();
    require(snapshot && snapshot->jobs.size() == 6, "confirmed jobs persisted");
    using namespace std::string_literals;
    for (const auto &key : {"browser"s, "gated"s, "links1"s + '\0' + "0", "links2"s + '\0' + "0",
                            "links2"s + '\0' + "1"}) {
        AddJobRequest job;
        job.requestId = key;
        job.url = "https://example.org/replay";
        job.startMode = StartMode::Manual;
        require(engine.addJob(job).ok() && engine.snapshot()->jobs.size() == 6,
                "persisted request ID");
    }
}

void roundTrip(const fs::path &app, const fs::path &native, const Scratch &temp) {
    LiveDownloadEngine engine(temp.dir / "engine");
    auto settings = engine.settings();
    settings.defaultSaveDir = utf8(temp.dir);
    engine.updateSettings(settings);
    nuski::EventLoop loop;
    IpcBridge bridge(temp.endpoint);
    const auto owner = std::this_thread::get_id();
    int pings = 0;
    int deliveries = 0;
    std::vector<std::string> imported;
    std::vector<std::size_t> chunks;
    bridge.start(loop, [&](const IpcBridge::Request &request, IpcBridge::Reply reply) {
        require(std::this_thread::get_id() == owner, "wrong dispatch thread");
        ++deliveries;
        if (request.message.action == nmhost::RequestAction::Ping) {
            ++pings;
            loop.post([reply] { reply.finish({}); });
            return;
        }
        if (request.message.url.ends_with("/deny")) {
            reply.finish("Declined");
            return;
        }
        if (request.cliDirectory && !request.message.links.empty() &&
            request.message.links.front().url.starts_with("https://example.org/chunk/")) {
            chunks.push_back(request.message.links.size());
            for (const auto &link : request.message.links)
                imported.push_back(link.url);
            reply.finish({});
            return;
        }
        auto jobs = jobRequests(request, engine.settings());
        for (auto &job : jobs)
            job.startMode = StartMode::Manual;
        reply.finish(enqueue(engine, jobs) ? "" : "Engine failure");
    });

    auto send = [&](const std::string &json, bool ok, const std::string &id) {
        std::string frame;
        require(nmhost::encodeFrame(json, frame), "encode native frame");
        auto output = pump(loop, [&] {
            return run(native, {"--no-spawn", "--endpoint", utf8(temp.endpoint)}, frame);
        });
        nmhost::FrameDecoder decoder;
        decoder.append(output);
        auto reply = decoder.next();
        require(reply.status == nmhost::FrameReadStatus::Message, "missing native reply");
        checkReply(reply.payload, ok, id);
        require(decoder.next().status == nmhost::FrameReadStatus::NeedMoreData, "extra frame");
    };
    send(R"({"version":1,"requestId":"p","action":"ping"})", true, "p");
    require(pings == 1, "native ping");
    const auto single =
        R"({"version":1,"requestId":"one","action":"enqueue","url":"https://example.org/a.zip"})";
    send(single, true, "one");
    auto view = engine.snapshot();
    require(view && view->jobs.size() == 1 && view->jobs.front().record.fromBrowser &&
                view->jobs.front().record.url == "https://example.org/a.zip",
            "missing browser job");
    send(single, true, "one");
    auto repeated = engine.snapshot();
    require(repeated->jobs.size() == 1 &&
                repeated->jobs.front().record.id == view->jobs.front().record.id,
            "duplicate job");
    const auto links =
        R"({"version":1,"requestId":"two","action":"enqueue_links","links":[{"url":"https://example.org/b"},{"url":"ftp://example.org/c"}]})";
    send(links, true, "two");
    send(links, true, "two");
    require(engine.snapshot()->jobs.size() == 3, "batch idempotency");
    const int before = deliveries;
    const auto forbidden =
        R"({"version":1,"requestId":"bad","action":"enqueue","url":"https://example.org/a","saveDir":"elsewhere"})";
    send(forbidden, false, "");
    send(R"({"version":1,"requestId":"bad","action":"ping","cliDirectory":""})", false, "");
    pump(loop, [&] {
        LocalSocket client;
        require(client.connect(temp.endpoint, Framing::LengthPrefixed, 1000) &&
                    client.send(forbidden, 1000),
                "direct invalid request");
        checkReply(client.receive(2000).value_or(""), false, "");
        LocalSocket invalid;
        auto payload = R"({"version":1,"requestId":"utf","action":"ping","cliDirectory":")" +
                       temp.dir.generic_string() + "/\xff\"}";
        require(invalid.connect(temp.endpoint, Framing::LengthPrefixed, 1000) &&
                    invalid.send(payload, 1000),
                "send invalid UTF-8");
        checkReply(invalid.receive(2000).value_or(""), false, "");
    });
    require(deliveries == before, "invalid input reached engine");

    require(pump(loop, [&] { return IpcBridge::tryForwardCli(temp.endpoint); }) && pings == 2,
            "CLI ping");
    require(!pump(loop,
                  [&] {
                      return IpcBridge::tryForwardCli(temp.endpoint, {"https://example.org/deny"});
                  }),
            "negative acknowledgement");
    require(pump(loop,
                 [&] {
                     return IpcBridge::tryForwardCli(temp.endpoint, {"https://example.org/cli"},
                                                     utf8(temp.dir));
                 }),
            "CLI enqueue");
    view = engine.snapshot();
    require(view->jobs.size() == 4 && !view->jobs.back().record.fromBrowser &&
                view->jobs.back().record.saveDir == utf8(temp.dir) &&
                view->jobs.back().record.url == "https://example.org/cli",
            "CLI destination");

    const auto list = temp.dir / "downloads.lst";
    std::ofstream(list) << "# sample\nhttps://example.org/d\nhttps://example.org/e\n";
    pump(loop, [&] {
        run(app, {"--data-dir", utf8(temp.dir / "client"), "--endpoint", utf8(temp.endpoint),
                  "--import-list", utf8(list), "--save-dir", utf8(temp.dir)});
        run(app, {"--data-dir", utf8(temp.dir / "client"), "--endpoint", utf8(temp.endpoint),
                  "https://example.org/f", utf8(temp.dir)});
    });
    require(engine.snapshot()->jobs.size() == 7, "compiled CLI handoff");
    std::vector<std::string> urls;
    for (std::size_t i = 0; i <= nmhost::maxLinksPerMessage; ++i)
        urls.push_back("https://example.org/chunk/" + std::to_string(i));
    require(pump(loop, [&] { return IpcBridge::tryForwardCli(temp.endpoint, urls); }) &&
                chunks == std::vector<std::size_t>{nmhost::maxLinksPerMessage, 1} &&
                imported == urls,
            "chunked CLI batch");
}

void mismatchedAck(const Scratch &temp) {
    LocalServer server;
    require(server.listen(temp.endpoint, Framing::LengthPrefixed), "test listener");
    auto client =
        std::async(std::launch::async, [&] { return IpcBridge::tryForwardCli(temp.endpoint); });
    auto socket = server.accept(2000);
    require(socket && socket->receive(1000) && socket->send(nmhost::makeOkResponse("wrong"), 1000),
            "fake reply");
    require(!client.get(), "mismatched request ID accepted");
}

void shutdown(const Scratch &temp) {
    nuski::EventLoop loop;
    std::optional<IpcBridge::Reply> pending;
    auto bridge = std::make_unique<IpcBridge>(temp.endpoint);
    bridge->start(loop, [&](const auto &, auto reply) { pending = reply; });
    LocalSocket socket;
    require(socket.connect(temp.endpoint, Framing::LengthPrefixed, 1000) &&
                socket.send(R"({"version":1,"requestId":"pending","action":"ping"})", 1000),
            "pending request");
    const auto limit = IpcBridge::Clock::now() + 2s;
    while (!pending && IpcBridge::Clock::now() < limit)
        loop.runOnce(20);
    require(pending.has_value(), "handler not called");
    const auto start = IpcBridge::Clock::now();
    bridge.reset();
    require(IpcBridge::Clock::now() - start < 1s, "shutdown waited for UI");
    pending->finish({});
    require(!socket.receive(500), "late confirmation acknowledged");
}

void png(const fs::path &path, unsigned width, unsigned height) {
    std::array<unsigned char, 24> bytes{};
    std::ifstream file(path, std::ios::binary);
    file.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    constexpr std::array<unsigned char, 8> magic{137, 80, 78, 71, 13, 10, 26, 10};
    auto dimension = [&](std::size_t offset) {
        unsigned value = 0;
        for (std::size_t i = 0; i < 4; ++i)
            value = value * 256 + bytes[offset + i];
        return value;
    };
    require(file && fs::file_size(path) > bytes.size() &&
                std::equal(magic.begin(), magic.end(), bytes.begin()) && dimension(16) == width &&
                dimension(20) == height,
            "invalid " + utf8(path.filename()));
}

void headless(const fs::path &app, const Scratch &temp) {
    run(app, {"--add-url"}, {}, 2);
    run(app, {"--headless-audit"});
    auto dir = temp.dir / "images";
    run(app, {"--capture-screenshots", utf8(dir)});
    for (auto name : {"workbench_light.png", "workbench_dark.png", "workbench_compact_dark.png",
                      "options_general_dark.png", "options_appearance_dark.png",
                      "site_explorer_dark.png", "link_grabber_dark.png", "batch_wildcard_dark.png",
                      "theme_nord_dark.png", "theme_paper_light.png", "theme_solarized_dark.png"})
        png(dir / name, 1280, 820);
    for (auto name : {"drop_zone_dark.png", "drop_zone_light.png"})
        png(dir / name, 260, 112);
    auto output = run(app, {"--agent-stdio"},
                      R"({"jsonrpc":"2.0","id":1,"method":"session.hello"})"
                      "\n");
    auto parsed = JsonValue::parse(output);
    auto *object = parsed ? parsed->getIf<JsonValue::Object>() : nullptr;
    auto *hello = object && object->contains("result")
                      ? object->at("result").getIf<JsonValue::Object>()
                      : nullptr;
    require(hello && object->at("jsonrpc") == JsonValue("2.0") &&
                object->at("id") == JsonValue(1) && hello->at("protocolVersion") == JsonValue(2) &&
                hello->contains("capabilities"),
            "invalid agent session.hello response");
}
} // namespace

int main(int argc, char **argv) {
    try {
        require(argc == 3, "expected app and native host binaries");
        Scratch temp;
        cliParsing(temp);
        releaseWorkflow(temp);
        confirmations(temp);
        persistedRequests(temp);
        headless(argv[1], temp);
        roundTrip(argv[1], argv[2], temp);
        mismatchedAck(temp);
        shutdown(temp);
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
