// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "ipc_bridge.h"

#include <algorithm>
#include <condition_variable>
#include <future>
#include <mutex>
#include <nuski/core/fs.h>
#include <stdexcept>

namespace fractureget {
namespace {
namespace fs = std::filesystem;
using namespace std::chrono_literals;
using namespace nuski::core;

fs::path socketPath(const fs::path &endpoint) {
    return endpoint.empty() ? StandardPaths::runtimeDir() / "fractureget" / "ipc.sock"
                            : fs::absolute(endpoint);
}

constexpr JsonParseOptions strict{.rejectDuplicateKeys = true, .maxDepth = 16};

// The native host validates and reserializes browser messages, rejecting all
// unknown keys. Only a same-user local client can send this extra CLI field.
nmhost::ValidationResult decode(std::string_view payload, IpcBridge::Request &request) {
    if (payload.size() <= nmhost::maxMessageBytes && nmhost::isValidUtf8(payload)) {
        auto parsed = JsonValue::parse(payload, strict);
        auto *object = parsed ? parsed->getIf<JsonValue::Object>() : nullptr;
        if (object && object->contains("cliDirectory")) {
            auto *dir = object->at("cliDirectory").getIf<std::string>();
            if (dir && dir->find('\0') == std::string::npos &&
                (dir->empty() ||
                 fs::path(std::u8string_view(reinterpret_cast<const char8_t *>(dir->data()),
                                             dir->size()))
                     .is_absolute())) {
                request.cliDirectory = *dir;
                object->erase("cliDirectory");
                return nmhost::validateRequestJson(parsed->serialize());
            }
        }
    }
    return nmhost::validateRequestJson(payload);
}

struct Pending {
    std::mutex mutex;
    std::condition_variable ready;
    std::optional<std::string> result;
};
} // namespace

IpcBridge::IpcBridge(const fs::path &endpoint) {
    auto path = socketPath(endpoint);
    // LocalServer creates and verifies the private immediate parent itself.
    if (endpoint.empty())
        fs::create_directories(path.parent_path().parent_path());
    std::string error;
    if (!server_.listen(path, Framing::LengthPrefixed, &error))
        throw std::runtime_error("Cannot listen for local requests: " + error);
}

IpcBridge::~IpcBridge() {
    stopping_.store(true);
    if (acceptor_.joinable())
        acceptor_.join();
    // Only the acceptor touches the listener until join has completed.
    server_.close();
}

void IpcBridge::start(nuski::EventLoop &loop, Handler handler) {
    if (!handler || acceptor_.joinable())
        throw std::logic_error("Invalid IPC handler or duplicate start");
    acceptor_ = std::thread([this, poster = loop.poster(), handler = std::move(handler)] {
        std::vector<std::future<void>> clients;
        while (!stopping_.load()) {
            try {
                std::erase_if(clients, [](auto &future) {
                    return future.wait_for(0ms) == std::future_status::ready;
                });
                if (clients.size() >= 8) {
                    std::this_thread::sleep_for(20ms);
                    continue;
                }
                if (auto socket = server_.accept(50)) {
                    clients.push_back(std::async(
                        std::launch::async, [this, peer = std::move(*socket), poster,
                                             handler]() mutable { serve(peer, poster, handler); }));
                }
            } catch (const std::exception &) {
                // A failed connection must neither terminate nor spin the acceptor.
                std::this_thread::sleep_for(10ms);
            }
        }
    });
}

void IpcBridge::serve(nuski::core::LocalSocket &socket, const nuski::EventLoop::Poster &poster,
                      const Handler &handler) {
    // Each native-host transaction opens a fresh connection. Poll in short
    // slices so neither an idle peer nor a modal dialog delays shutdown.
    const auto readLimit = Clock::now() + 2s;
    nuski::core::ReceiveResult frame;
    do {
        if (stopping_.load() || Clock::now() >= readLimit)
            return;
        frame = socket.receiveResult(50);
    } while (frame.status == ReceiveStatus::Timeout);
    if (frame.status != ReceiveStatus::Ok)
        return;

    Request request;
    auto validation = decode(frame.payload, request);
    if (!validation.ok) {
        socket.send(nmhost::makeErrorResponse(validation.requestId, validation.error), 200);
        return;
    }
    request.message = std::move(validation.request);
    const auto deadline =
        Clock::now() +
        (request.cliDirectory || request.message.action == nmhost::RequestAction::Ping ? 5s : 90s);
    auto pending = std::make_shared<Pending>();
    std::weak_ptr<Pending> weak = pending;
    Reply reply{deadline, [weak](std::string error) {
                    if (auto state = weak.lock()) {
                        std::lock_guard lock(state->mutex);
                        if (!state->result) {
                            state->result = std::move(error);
                            state->ready.notify_one();
                        }
                    }
                }};
    // Never capture the bridge in posted work. A queued callback becomes
    // inert when the client times out or the bridge is destroyed.
    if (!poster.post([weak, handler, request = std::move(request), reply] {
            if (weak.expired() || Clock::now() >= reply.deadline)
                return;
            try {
                handler(request, reply);
            } catch (...) {
                reply.finish("Request failed");
            }
        }))
        reply.finish("Application unavailable");

    std::unique_lock lock(pending->mutex);
    while (!pending->result && !stopping_.load() && Clock::now() < deadline)
        pending->ready.wait_until(lock, std::min(deadline, Clock::now() + 50ms));
    if (stopping_.load())
        return;
    if (!pending->result)
        pending->result = "Confirmation timed out";
    const auto error = std::move(*pending->result);
    lock.unlock();
    const auto &id = validation.requestId;
    socket.send(error.empty() ? nmhost::makeOkResponse(id) : nmhost::makeErrorResponse(id, error),
                200);
}

bool IpcBridge::tryForwardCli(const fs::path &endpoint, const std::vector<std::string> &urls,
                              const std::string &directory, bool *connected) {
    const auto path = socketPath(endpoint);
    if (connected)
        *connected = false;
    std::size_t offset = 0;
    do {
        LocalSocket socket;
        if (!socket.connect(path, Framing::LengthPrefixed, 300))
            return false;
        // Keep this true on partial failure so the caller never replays earlier batches.
        if (connected)
            *connected = true;
        nmhost::ValidatedRequest message;
        message.requestId = uuidV4();
        auto count = std::min(nmhost::maxLinksPerMessage, urls.size() - offset);
        if (urls.size() == 1) {
            message.action = nmhost::RequestAction::Enqueue;
            message.url = urls.front();
        } else if (count) {
            message.action = nmhost::RequestAction::EnqueueLinks;
            for (std::size_t i = 0; i < count; ++i)
                message.links.push_back({urls[offset + i], {}, {}});
        }
        std::string payload;
        for (;;) {
            auto json = JsonValue::parse(message.toJson());
            auto *fields = json ? json->getIf<JsonValue::Object>() : nullptr;
            if (!fields)
                return false;
            (*fields)["cliDirectory"] = directory;
            payload = json->serialize();
            if (payload.size() <= nmhost::maxMessageBytes)
                break;
            // Long, escaped URLs can hit the frame limit before the row limit.
            if (count <= 1)
                return false;
            count /= 2;
            message.links.resize(count);
        }
        if (!socket.send(payload, 1000))
            return false;
        auto response = socket.receive(6000);
        if (!response)
            return false;
        auto ack = JsonValue::parse(*response, strict);
        const auto *object = ack ? ack->getIf<JsonValue::Object>() : nullptr;
        if (!object || !object->contains("ok") || object->at("ok") != JsonValue(true) ||
            !object->contains("requestId") ||
            object->at("requestId") != JsonValue(message.requestId))
            return false;
        offset += count;
    } while (offset < urls.size());
    return true;
}

} // namespace fractureget
