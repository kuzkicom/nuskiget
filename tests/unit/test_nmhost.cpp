// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "browser_installer.h"
#include "nmhost_framing.h"

#include <nuski/core/crypto.h>
#include <nuski/core/ipc.h>
#include <nuski/core/json.h>
#include <nuski/core/process.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#ifndef _WIN32
#include <sys/stat.h>
#endif

namespace {

using fractureget::nmhost::Browser;
using fractureget::nmhost::BrowserInstaller;
using fractureget::nmhost::FrameDecoder;
using fractureget::nmhost::FrameReadStatus;
using nuski::core::JsonValue;
using Path = std::filesystem::path;

constexpr std::string_view testRequestId = "01234567-89ab-4cde-8f01-23456789abcd";
constexpr std::string_view chromiumOrigin =
    "chrome-extension://cgcifcjchkfpdbihgakblfeddfmekned/";

#define CHECK(condition)                                                                               \
    do {                                                                                               \
        if (!(condition)) {                                                                            \
            std::fprintf(stderr, "line %d: %s\n", __LINE__, #condition);                              \
            std::abort();                                                                              \
        }                                                                                              \
    } while (false)

std::string utf8Path(const Path& path) {
    const auto utf8 = path.u8string();
    return std::string(utf8.begin(), utf8.end());
}

std::string requestJson(std::string_view action, std::string_view extra = {}) {
    std::string json = R"({"version":1,"requestId":"01234567-89ab-4cde-8f01-23456789abcd","action":")";
    json += action;
    json += '"';
    if (!extra.empty()) {
        json += ',';
        json += extra;
    }
    json += '}';
    return json;
}

std::string enqueueJson(std::string_view url, std::string_view extra = {}) {
    std::string suffix = R"("url":")";
    suffix += url;
    suffix += '"';
    if (!extra.empty()) {
        suffix += ',';
        suffix += extra;
    }
    return requestJson("enqueue", suffix);
}

void appendHeader(std::string& output, std::uint32_t length) {
    char header[4]{};
    std::memcpy(header, &length, sizeof(header));
    output.append(header, sizeof(header));
}

void framingTests() {
    const std::string message = R"({"version":1,"requestId":"test","action":"ping"})";
    std::string frame;
    std::string error;
    CHECK(fractureget::nmhost::encodeFrame(message, frame, &error));
    CHECK(frame.size() == message.size() + 4);

    FrameDecoder whole;
    whole.append(frame);
    auto result = whole.next();
    CHECK(result.status == FrameReadStatus::Message);
    CHECK(result.payload == message);
    CHECK(whole.next().status == FrameReadStatus::NeedMoreData);

    FrameDecoder fragmented;
    fragmented.append(frame.substr(0, 1));
    CHECK(fragmented.next().status == FrameReadStatus::NeedMoreData);
    fragmented.append(frame.substr(1, 2));
    CHECK(fragmented.next().status == FrameReadStatus::NeedMoreData);
    fragmented.append(frame.substr(3, 5));
    CHECK(fragmented.next().status == FrameReadStatus::NeedMoreData);
    fragmented.append(frame.substr(8));
    result = fragmented.next();
    CHECK(result.status == FrameReadStatus::Message && result.payload == message);

    FrameDecoder zero;
    std::string zeroFrame;
    appendHeader(zeroFrame, 0);
    zero.append(zeroFrame);
    result = zero.next();
    CHECK(result.status == FrameReadStatus::Error && zero.failed());

    FrameDecoder maximum;
    std::string maximumFrame;
    appendHeader(maximumFrame, 0xFFFFFFFFu);
    maximum.append(maximumFrame);
    result = maximum.next();
    CHECK(result.status == FrameReadStatus::Error && maximum.failed());
    CHECK(result.error.find("1 MiB") != std::string::npos);

    FrameDecoder oversized;
    std::string oversizedFrame;
    appendHeader(oversizedFrame, fractureget::nmhost::maxMessageBytes + 1u);
    oversized.append(oversizedFrame);
    result = oversized.next();
    CHECK(result.status == FrameReadStatus::Error && oversized.failed());

    std::string outbound;
    CHECK(!fractureget::nmhost::encodeFrame("", outbound, &error));
    CHECK(fractureget::nmhost::encodeFrame(message, outbound, &error));
    const std::string tooLarge(static_cast<std::size_t>(fractureget::nmhost::maxMessageBytes) + 1u,
                               'x');
    CHECK(!fractureget::nmhost::encodeFrame(tooLarge, outbound, &error));
}

void directReadFrameRejectionTests() {
    constexpr std::array lengths{0u, 0xFFFFFFFFu, fractureget::nmhost::maxMessageBytes + 1u};
    for (const auto length : lengths) {
        std::FILE* input = std::tmpfile();
        CHECK(input != nullptr);
        char header[4]{};
        std::memcpy(header, &length, sizeof(header));
        CHECK(std::fwrite(header, 1, sizeof(header), input) == sizeof(header));
        CHECK(std::fseek(input, 0, SEEK_SET) == 0);
        std::string message;
        std::string error;
        const auto status = fractureget::nmhost::readFrame(input, message, &error);
        CHECK(status == FrameReadStatus::Error);
        CHECK(message.empty());
        CHECK(!error.empty());
        CHECK(std::fclose(input) == 0);
    }
}

void validationSuccessTests() {
    auto valid = fractureget::nmhost::validateRequestJson(enqueueJson("https://example.org/file.zip"));
    CHECK(valid.ok);
    CHECK(valid.request.url == "https://example.org/file.zip");
    CHECK(valid.request.requestId == testRequestId);

    valid = fractureget::nmhost::validateRequestJson(enqueueJson(
        "ftp://mirror.example.org/pub/file.iso",
        R"("filename":"..\\..\\evil.exe","referer":"https://example.org/page","userAgent":"TestAgent/1.0")"));
    CHECK(valid.ok);
    CHECK(valid.request.filename == "evil.exe");
    CHECK(valid.request.toJson().find("..\\..\\") == std::string::npos);

    valid = fractureget::nmhost::validateRequestJson(enqueueJson(
        "https://example.org/protected.zip",
        R"("includeCookies":true,"cookies":"session=abc; theme=light")"));
    CHECK(valid.ok && valid.request.includeCookies);
    CHECK(valid.request.cookies == "session=abc; theme=light");

    const auto links = requestJson("enqueue_links",
        R"("links":[{"url":"https://example.org/a.zip","title":"A"},{"url":"ftp://example.org/b.iso","filename":"../../b.iso"}])");
    valid = fractureget::nmhost::validateRequestJson(links);
    CHECK(valid.ok);
    CHECK(valid.request.links.size() == 2);
    CHECK(valid.request.links[1].filename == "b.iso");
}

void validationRejectionTests() {
    CHECK(!fractureget::nmhost::validateRequestJson("not json").ok);
    CHECK(!fractureget::nmhost::validateRequestJson("{\"\xff\":\"invalid utf8\"}").ok);
    CHECK(!fractureget::nmhost::validateRequestJson(enqueueJson("file:///etc/passwd")).ok);
    CHECK(!fractureget::nmhost::validateRequestJson(enqueueJson("javascript:alert(1)")).ok);
    CHECK(!fractureget::nmhost::validateRequestJson(enqueueJson("gopher://example.org/file")).ok);
    CHECK(!fractureget::nmhost::validateRequestJson(enqueueJson("https:///missing-host")).ok);
    CHECK(!fractureget::nmhost::validateRequestJson(enqueueJson("https://example.org:abc/file")).ok);
    CHECK(!fractureget::nmhost::validateRequestJson(enqueueJson(
              "https://example.org/file", R"("saveDir":"../../target")")).ok);
    CHECK(!fractureget::nmhost::validateRequestJson(enqueueJson(
              "https://example.org/file", R"("scanner":"C:/scanner.exe")")).ok);
    CHECK(!fractureget::nmhost::validateRequestJson(enqueueJson(
              "https://example.org/file", R"("command":"rm -rf /")")).ok);
    CHECK(!fractureget::nmhost::validateRequestJson(enqueueJson(
              "https://example.org/file", R"("unexpected":true)")).ok);

    const std::string urlInjection = "https://example.org/file\\r\\nX-Injected: yes";
    CHECK(!fractureget::nmhost::validateRequestJson(enqueueJson(urlInjection)).ok);
    CHECK(!fractureget::nmhost::validateRequestJson(enqueueJson(
              "https://example.org/file", R"("referer":"https://example.org/\r\nx: y")")).ok);
    CHECK(!fractureget::nmhost::validateRequestJson(enqueueJson(
              "https://example.org/file", R"("userAgent":"good\r\nbad")")).ok);
    CHECK(!fractureget::nmhost::validateRequestJson(enqueueJson(
              "https://example.org/file", R"("cookies":"session=abc")")).ok);
    CHECK(!fractureget::nmhost::validateRequestJson(enqueueJson(
              "https://example.org/file", R"("includeCookies":true,"cookies":"a=b\r\nbad")")).ok);

    CHECK(!fractureget::nmhost::validateRequestJson(requestJson("launch")).ok);
    CHECK(!fractureget::nmhost::validateRequestJson(requestJson("enqueue")).ok);
    CHECK(!fractureget::nmhost::validateRequestJson(R"({"version":2,"requestId":"id","action":"ping"})").ok);
    CHECK(!fractureget::nmhost::validateRequestJson(R"({"version":1,"requestId":"bad id","action":"ping"})").ok);
}

Path makeTempRoot() {
    const auto root = std::filesystem::temp_directory_path()
        / ("fg-nmhost-test-" + nuski::core::uuidV4());
    std::filesystem::create_directories(root);
    return root;
}

void installerTests() {
    const auto root = makeTempRoot();
    const auto host = root / "bin" / "fractureget-nmhost";
    std::filesystem::create_directories(host.parent_path());
    std::ofstream(host, std::ios::binary) << "test host\n";

    constexpr std::array browsers{Browser::Chrome, Browser::Chromium, Browser::Edge,
                                  Browser::Brave, Browser::Firefox};
    std::vector<Path> manifestPaths;
    for (const Browser browser : browsers) {
        std::string error;
        CHECK(BrowserInstaller::install(browser, host, &error, root));
        CHECK(error.empty());
        manifestPaths.push_back(BrowserInstaller::manifestPath(browser, root));
    }

    for (std::size_t i = 0; i < browsers.size(); ++i) {
        for (std::size_t j = i + 1; j < browsers.size(); ++j)
            CHECK(manifestPaths[i] != manifestPaths[j]);

        std::string error;
        CHECK(BrowserInstaller::verify(browsers[i], host, &error, root));
        const auto manifestPath = manifestPaths[i];
        CHECK(std::filesystem::exists(manifestPath));
        std::ifstream input(manifestPath, std::ios::binary);
        const std::string manifest((std::istreambuf_iterator<char>(input)),
                                   std::istreambuf_iterator<char>());
        CHECK(manifest.find("com.fractureget.host") != std::string::npos);
        if (browsers[i] == Browser::Firefox) {
            CHECK(manifest.find("fractureget@cyberfracture.com") != std::string::npos);
            CHECK(manifest.find("allowed_extensions") != std::string::npos);
        } else {
            CHECK(manifest.find("chrome-extension://cgcifcjchkfpdbihgakblfeddfmekned/")
                  != std::string::npos);
            CHECK(manifest.find("allowed_origins") != std::string::npos);
        }
    }

    std::string error;
    CHECK(BrowserInstaller::uninstall(Browser::Chrome, &error, root));
    CHECK(!std::filesystem::exists(manifestPaths[0]));
    for (std::size_t i = 1; i < browsers.size(); ++i)
        CHECK(std::filesystem::exists(manifestPaths[i]));
    for (std::size_t i = 1; i < browsers.size(); ++i) {
        CHECK(BrowserInstaller::uninstall(browsers[i], &error, root));
        CHECK(!std::filesystem::exists(manifestPaths[i]));
    }
    std::filesystem::remove_all(root);
}

JsonValue::Object makeAck(std::string_view requestId, bool ok, std::string_view errorText = {}) {
    JsonValue::Object ack;
    ack["ok"] = ok;
    ack["requestId"] = std::string(requestId);
    if (!ok) ack["error"] = std::string(errorText);
    return ack;
}

struct ServerCapture {
    int attempts{0};
    int requestCount{0};
    std::string action;
    std::string url;
    std::size_t linkCount{0};
    bool ackSent{false};
};

void scriptedServer(nuski::core::LocalServer& server, ServerCapture& capture,
                    std::atomic<bool>& stop, bool positiveAck, std::string ackError) {
    while (!stop.load(std::memory_order_acquire)) {
        std::string error;
        auto accepted = server.accept(100, &error);
        if (!accepted) continue;
        ++capture.attempts;
        auto request = accepted->receiveJson(3000, &error);
        if (!request) continue;
        const auto* object = request->getIf<JsonValue::Object>();
        if (!object) continue;
        ++capture.requestCount;
        if (const auto action = object->find("action"); action != object->end()) {
            if (const auto* text = action->second.getIf<std::string>()) capture.action = *text;
        }
        if (const auto url = object->find("url"); url != object->end()) {
            if (const auto* text = url->second.getIf<std::string>()) capture.url = *text;
        }
        if (const auto links = object->find("links"); links != object->end()) {
            if (const auto* array = links->second.getIf<JsonValue::Array>())
                capture.linkCount = array->size();
        }
        const auto id = object->find("requestId");
        const auto* requestId = id == object->end() ? nullptr : id->second.getIf<std::string>();
        if (!requestId) continue;
        auto ack = makeAck(*requestId, positiveAck, ackError);
        capture.ackSent = accepted->sendJson(JsonValue(std::move(ack)), 3000, &error);
    }
}

struct RoundTripOutcome {
    bool launched{false};
    bool timedOut{false};
    int exitCode{-1};
    std::string stdoutData;
    std::string stderrData;
    std::string launchError;
    ServerCapture capture;
};

Path makeShortSocketRoot() {
    const auto id = nuski::core::uuidV4();
    const auto root = std::filesystem::temp_directory_path() / ("fg-" + id.substr(0, 8));
    std::filesystem::create_directories(root);
    return root;
}

RoundTripOutcome runRoundTrip(const char* binary, const std::string& request,
                              const std::vector<std::string>& callerArguments = {},
                              bool positiveAck = true, std::string ackError = {}) {
    RoundTripOutcome outcome;
    const auto root = makeShortSocketRoot();
    const auto socketDirectory = root / "fg";
    std::filesystem::create_directories(socketDirectory);
#ifndef _WIN32
    CHECK(::chmod(socketDirectory.c_str(), 0700) == 0);
#endif
    const auto endpoint = socketDirectory / "s.sock";

    nuski::core::LocalServer server;
    std::string error;
    CHECK(server.listen(endpoint, nuski::core::Framing::LengthPrefixed, &error));
    std::atomic<bool> stop{false};
    std::thread serverThread(scriptedServer, std::ref(server), std::ref(outcome.capture),
                             std::ref(stop), positiveAck, std::move(ackError));

    std::string inputFrame;
    CHECK(fractureget::nmhost::encodeFrame(request, inputFrame, &error));

    nuski::core::ProcessSpec spec;
    spec.executable = binary;
    spec.arguments = callerArguments;
    spec.arguments.push_back("--endpoint");
    spec.arguments.push_back(utf8Path(endpoint));
    spec.arguments.push_back("--no-spawn");
    spec.stdinData = inputFrame;
    spec.timeoutMs = 8000;
    const auto output = nuski::core::Process::exec(spec, &error);
    stop.store(true, std::memory_order_release);
    serverThread.join();
    server.close();

    outcome.launchError = error;
    if (output) {
        outcome.launched = true;
        outcome.timedOut = output->timedOut;
        outcome.exitCode = output->exitCode;
        outcome.stdoutData = output->stdoutData;
        outcome.stderrData = output->stderrData;
    }
    std::filesystem::remove_all(root);
    return outcome;
}

void checkResponse(const RoundTripOutcome& outcome, bool expectedOk,
                   std::string_view expectedError = {}) {
    CHECK(outcome.launched);
    CHECK(!outcome.timedOut);
    CHECK(outcome.exitCode == 0);
    CHECK(outcome.stderrData.empty());
    CHECK(outcome.capture.ackSent);

    FrameDecoder decoder;
    decoder.append(outcome.stdoutData);
    const auto frame = decoder.next();
    CHECK(frame.status == FrameReadStatus::Message);
    const auto parsed = JsonValue::parse(frame.payload);
    CHECK(parsed.has_value());
    const auto* object = parsed->getIf<JsonValue::Object>();
    CHECK(object != nullptr);
    const auto ok = object->find("ok");
    const auto id = object->find("requestId");
    CHECK(ok != object->end() && id != object->end());
    const auto* okValue = ok->second.getIf<bool>();
    const auto* idValue = id->second.getIf<std::string>();
    CHECK(okValue && *okValue == expectedOk);
    CHECK(idValue && *idValue == testRequestId);
    if (!expectedOk) {
        const auto error = object->find("error");
        CHECK(error != object->end());
        const auto* errorValue = error->second.getIf<std::string>();
        CHECK(errorValue && *errorValue == expectedError);
    }
    CHECK(decoder.next().status == FrameReadStatus::NeedMoreData);
}

void positiveRoundTripTests(const char* binary) {
    auto outcome = runRoundTrip(binary, requestJson("ping"));
    CHECK(outcome.capture.attempts == 1);
    CHECK(outcome.capture.requestCount == 1);
    CHECK(outcome.capture.action == "ping");
    checkResponse(outcome, true);

    outcome = runRoundTrip(binary, enqueueJson("https://example.org/file.zip"));
    CHECK(outcome.capture.attempts == 1);
    CHECK(outcome.capture.requestCount == 1);
    CHECK(outcome.capture.action == "enqueue");
    CHECK(outcome.capture.url == "https://example.org/file.zip");
    checkResponse(outcome, true);

    const auto links = requestJson("enqueue_links",
        R"("links":[{"url":"https://example.org/a.zip","title":"A"},{"url":"ftp://example.org/b.iso","filename":"../../b.iso"}])");
    outcome = runRoundTrip(binary, links);
    CHECK(outcome.capture.attempts == 1);
    CHECK(outcome.capture.requestCount == 1);
    CHECK(outcome.capture.action == "enqueue_links");
    CHECK(outcome.capture.linkCount == 2);
    checkResponse(outcome, true);
}

void browserInvocationTests(const char* binary) {
    auto outcome = runRoundTrip(binary, requestJson("ping"), {std::string(chromiumOrigin)});
    CHECK(outcome.capture.attempts == 1);
    CHECK(outcome.capture.action == "ping");
    checkResponse(outcome, true);

    outcome = runRoundTrip(binary, requestJson("ping"),
                           {std::string(chromiumOrigin), "--parent-window=12345"});
    CHECK(outcome.capture.attempts == 1);
    CHECK(outcome.capture.action == "ping");
    checkResponse(outcome, true);

    const auto manifestPath = std::filesystem::temp_directory_path()
        / "com.fractureget.host.firefox.json";
    outcome = runRoundTrip(binary, requestJson("ping"),
                           {utf8Path(manifestPath), "fractureget@cyberfracture.com"});
    CHECK(outcome.capture.attempts == 1);
    CHECK(outcome.capture.action == "ping");
    checkResponse(outcome, true);
}

void negativeAckRoundTripTest(const char* binary) {
    const auto outcome = runRoundTrip(binary, enqueueJson("https://example.org/file.zip"), {},
                                      false, "rejected");
    CHECK(outcome.capture.attempts == 1);
    CHECK(outcome.capture.requestCount == 1);
    CHECK(outcome.capture.action == "enqueue");
    checkResponse(outcome, false, "rejected");
}

void commandLineRejectionTests(const char* binary) {
    nuski::core::ProcessSpec spec;
    spec.executable = binary;
    spec.arguments = {"--endpoint"};
    spec.timeoutMs = 3000;
    std::string error;
    const auto output = nuski::core::Process::exec(spec, &error);
    CHECK(output.has_value());
    CHECK(!output->timedOut);
    CHECK(output->exitCode == 2);
    CHECK(output->stderrData.find("Missing path after --endpoint") != std::string::npos);
}

} // namespace

int main(int argc, char** argv) {
    const char* binary = argc > 1 ? argv[1] : nullptr;
    CHECK(binary != nullptr && std::filesystem::exists(binary));
    framingTests();
    directReadFrameRejectionTests();
    validationSuccessTests();
    validationRejectionTests();
    installerTests();
    positiveRoundTripTests(binary);
    browserInvocationTests(binary);
    negativeAckRoundTripTest(binary);
    commandLineRejectionTests(binary);
    std::puts("test_nmhost: all tests passed");
    return 0;
}
