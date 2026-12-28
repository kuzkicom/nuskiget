// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include "core/url_utils.h"
#include "ipc_bridge.h"
#include <fg/engine_facade.h>

namespace fractureget {

inline std::vector<AddJobRequest> jobRequests(const IpcBridge::Request &request,
                                              const AppSettings &settings) {
    const auto &message = request.message;
    std::vector<AddJobRequest> jobs;
    bool includeCookies =
        settings.enableCookies && message.includeCookies && !message.cookies.empty();
    // A shared cookie header has no per-link origin. Keep it off mixed-origin batches.
    if (includeCookies && message.action == nmhost::RequestAction::EnqueueLinks &&
        !message.links.empty()) {
        const auto first = downloadUrl(message.links.front().url);
        for (const auto &link : message.links) {
            const auto url = downloadUrl(link.url);
            if (!first || !url || url->host != first->host || url->scheme != first->scheme ||
                url->port != first->port) {
                includeCookies = false;
                break;
            }
        }
    }
    auto add = [&](const std::string &url, const std::string &filename, std::string key) {
        auto &job = jobs.emplace_back();
        job.requestId = std::move(key);
        job.url = url;
        job.duplicate = DuplicatePolicy::Skip;
        job.fileName = filename;
        job.splits = settings.defaultSplits;
        job.fromBrowser = !request.cliDirectory;
        if (request.cliDirectory)
            job.saveDir = *request.cliDirectory;
        if (settings.sendReferer)
            job.referer = message.referer;
        job.userAgent = message.userAgent;
        if (includeCookies)
            job.cookies = message.cookies;
    };
    if (message.action == nmhost::RequestAction::Enqueue)
        add(message.url, message.filename, message.requestId);
    else if (message.action == nmhost::RequestAction::EnqueueLinks) {
        for (const auto &link : message.links) {
            // NUL cannot occur in a validated ID. Separate batch indices from single-job keys.
            add(link.url, link.filename, message.requestId + '\0' + std::to_string(jobs.size()));
            jobs.back().comment = link.title;
        }
    }
    return jobs;
}

inline bool enqueue(IDownloadEngine &engine, const std::vector<AddJobRequest> &jobs) {
    if (jobs.size() == 1)
        return engine.addJob(jobs.front()).ok();
    return !jobs.empty() && engine.addBatchJobs(jobs).ok();
}

} // namespace fractureget
