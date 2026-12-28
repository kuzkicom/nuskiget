// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include "bandwidth_limiter.h"
#include "net/ftp_client.h"
#include "net/http_client.h"
#include "rules_and_site_manager.h"
#include "storage/disk_executor.h"

#include <atomic>
#include <chrono>
#include <map>
#include <mutex>
#include <thread>

namespace fractureget {

// Shared by all supervisors. No network or disk call holds the accounting lock.
class TransferPool {
  public:
    void latency(std::uint32_t ms);
    void configure(const AppSettings&, const std::vector<SiteLimitRule>&);
    // Returns the effective bytes/s after accounting for this sample.
    std::uint64_t sample(std::uint64_t bytesPerSecond);
    std::optional<SiteManager::Slot> acquire(std::string_view host, const JobId& file);
    void release(SiteManager::Slot slot);
    bool pace(const JobId&, std::uint32_t jet, std::size_t bytes, const CancelToken&,
              std::uint32_t priority = 1);

  private:
    std::mutex mutex_;
    std::optional<std::uint32_t> rtt_;
    SiteManager sites_{48, {}};
    std::optional<SiteManager> next_;
    BandwidthLimiter limiter_{SpeedLimitMode::Unlimited};
    std::map<std::pair<JobId, std::uint32_t>, std::uint64_t> pending_;
};

// Resolved credentials are transient, scoped to the primary origin.
struct TransferOptions {
    AppSettings settings;
    std::vector<net::Proxy> proxies;
    std::string username, password;

    net::Proxy proxy(const JobRecord&, bool ftp, std::uint32_t index) const;
    net::HttpRequest http(const JobRecord&, const std::string& url, std::uint32_t index = 0) const;
    net::FtpRequest ftp(const JobRecord&, const std::string& url, std::uint32_t index = 0) const;
    Result<net::HttpResponse> probe(const JobRecord&, const std::string& url, const CancelToken&,
                                    net::LogFn = {}, bool conditional = false,
                                    std::chrono::seconds* retryAfter = nullptr) const;
};

std::int64_t serverTime(const std::string& value, bool ftp);

class JobSupervisor {
  public:
    struct Events {
        bool automaticName{};
        std::function<void(const std::string&, const Error&)> mirrorResult;
        std::function<TransferOptions()> options;
        std::function<void(LogEntry)> log;
        std::function<void(const JobRowView&)> progress;
        std::function<void(JobRecord&, FileSink&)> finalize;
        std::function<void(JobRowView, Error, std::chrono::seconds)> finished;
    };
    JobSupervisor(JobRecord job, DiskExecutor&, TransferPool&, Events);
    ~JobSupervisor();
    void cancel();
    void setSplits(std::uint32_t count);

  private:
    struct Run;
    CancelToken stop_;
    std::atomic<std::uint32_t> target_;
    std::thread thread_;
};
} // namespace fractureget
