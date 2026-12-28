// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include "nmhost/nmhost_framing.h"
#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <nuski/core/event_loop.h>
#include <nuski/core/ipc.h>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace fractureget {

class IpcBridge final {
  public:
    struct Request {
        nmhost::ValidatedRequest message;
        // Only the local command line can supply a destination (possibly empty).
        std::optional<std::string> cliDirectory;
    };

    using Clock = std::chrono::steady_clock;
    struct Reply {
        Clock::time_point deadline;
        std::function<void(std::string)> finish; // empty error means accepted
    };
    using Handler = std::function<void(const Request &, Reply)>;

    // Bind before opening the catalog. Start dispatch only once the UI is ready.
    explicit IpcBridge(const std::filesystem::path &endpoint = {});
    ~IpcBridge();
    void start(nuski::EventLoop &loop, Handler handler);

    // A connected peer that declines or fails to reply must not trigger a second instance.
    static bool tryForwardCli(const std::filesystem::path &endpoint,
                              const std::vector<std::string> &urls = {},
                              const std::string &directory = {}, bool *connected = nullptr);

  private:
    nuski::core::LocalServer server_;
    std::atomic<bool> stopping_{false};
    std::thread acceptor_;
    void serve(nuski::core::LocalSocket &socket, const nuski::EventLoop::Poster &poster,
               const Handler &handler);
};
} // namespace fractureget
