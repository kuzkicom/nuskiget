// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "app_controller.h"

#include "core/url_utils.h"
#include "job_requests.h"
#include "ui/controls.h"
#include "ui/workbench_window.h"
#include <algorithm>
#include <unordered_map>

namespace fractureget {
namespace {
namespace ui = nuski::ui;
using Action = nmhost::RequestAction;

void closeMenus(WorkbenchWindow &host) {
    // A ComboBox can own a chain of menus. Dismiss only existing transient layers.
    for (auto remaining = host.children().size();
         remaining && dynamic_cast<ui::PopupMenu *>(host.top()); --remaining)
        if (!host.close(host.ctx()))
            break;
}

Error invalidConfirmation() {
    return {ErrorCode::InvalidArgument, 0, "Select the original browser download or cancel"};
}
} // namespace

struct AppController::Confirmation {
    nuski::WeakRef<ui::ModalDialog> dialog;
    IpcBridge::Clock::time_point deadline;
    bool links;
    std::vector<AddJobRequest> jobs;
    bool submitted = false;

    bool active() const {
        bool current = false;
        dialog.invoke([&](auto &form) {
            auto *stack = ui::OverlayStack::ancestor(form);
            current = form.visible && stack && stack->top() == &form;
        });
        return current && !submitted && IpcBridge::Clock::now() < deadline;
    }
};

Result<JobId> AppController::addJob(const AddJobRequest &job) {
    auto pending = pending_.lock();
    if (!pending || pending->links)
        return engine_.addJob(job);
    const auto &source = pending->jobs.front();
    // Never attach browser headers or an idempotency key to a replacement URL.
    if (!pending->active() || job.url != source.url)
        return invalidConfirmation();
    auto enriched = job; // Keep the user's edits to name, referer, comment and options.
    enriched.fromBrowser = source.fromBrowser;
    enriched.destinationConfirmed = true;
    enriched.requestId = source.requestId;
    enriched.userAgent = source.userAgent;
    enriched.cookies = source.cookies;
    auto result = engine_.addJob(enriched);
    pending->submitted = result.ok();
    return result;
}

Result<std::vector<JobId>> AppController::addBatchJobs(const std::vector<AddJobRequest> &jobs) {
    auto pending = pending_.lock();
    if (!pending || !pending->links)
        return engine_.addBatchJobs(jobs);
    if (!pending->active() || jobs.empty())
        return invalidConfirmation();

    // Link Grabber filters and deduplicates normalized URLs. Keep each original
    // index's request key even if the user selected only a subset of rows.
    std::unordered_map<std::string, std::vector<const AddJobRequest *>> byUrl;
    for (const auto &source : pending->jobs)
        byUrl[source.url].push_back(&source);
    std::vector<AddJobRequest> enriched;
    for (const auto &job : jobs) {
        auto it = byUrl.find(job.url);
        if (it == byUrl.end())
            return invalidConfirmation();
        for (const auto *source : it->second) {
            auto &next = enriched.emplace_back(job);
            next.fromBrowser = true;
            next.destinationConfirmed = true;
            next.requestId = source->requestId;
            next.cookies = source->cookies;
            next.referer = source->referer;
            next.userAgent = source->userAgent;
            if (next.fileName.empty())
                next.fileName = source->fileName;
            if (next.comment.empty())
                next.comment = source->comment;
        }
    }
    auto result = engine_.addBatchJobs(enriched);
    pending->submitted = result.ok();
    return result;
}

void AppController::confirm(WorkbenchWindow &host, const nmhost::ValidatedRequest &message,
                            std::vector<AddJobRequest> jobs, IpcBridge::Reply reply) {
    if (std::any_of(host.children().begin(), host.children().end(), [](const auto &child) {
            return child->visible && dynamic_cast<ui::ModalDialog *>(child.get());
        })) {
        reply.finish("Another dialog is open");
        return;
    }
    closeMenus(host);
    const bool links = message.action == Action::EnqueueLinks;
    std::string seed;
    auto encodedForLinks = [](std::string_view url) {
        std::string out;
        out.reserve(url.size());
        for (char ch : url) {
            switch (ch) {
            case ' ':
                out += "%20";
                break;
            case '<':
                out += "%3C";
                break;
            case '>':
                out += "%3E";
                break;
            case '"':
                out += "%22";
                break;
            case '\'':
                out += "%27";
                break;
            default:
                out += ch;
                break;
            }
        }
        return out;
    };
    for (auto &job : jobs) {
        auto url = downloadUrl(job.url);
        if (!url) {
            reply.finish("Invalid browser link");
            return;
        }
        if (!links) {
            job.url = url->toString();
            seed = job.url;
            break;
        }
        job.url = encodedForLinks(url->toString());
        if (!seed.empty())
            seed += '\n';
        // The grabber decodes HTML ampersands even for plain-text input.
        for (char ch : job.url) {
            if (ch == '&')
                seed += "&amp;";
            else
                seed += ch;
        }
    }
    host.input = std::move(seed);
    host.dialog(links ? "links" : "new");
    auto *dialog = dynamic_cast<ui::ModalDialog *>(host.top());
    if (!dialog) {
        reply.finish("Cannot open download dialog");
        return;
    }
    if (links) {
        auto *all = dynamic_cast<ui::Button *>(dialog->find("links.all"));
        if (!all) {
            dialog->reject();
            reply.finish("Link selection unavailable");
            return;
        }
        all->activate(host.ctx());
    } else {
        auto &job = jobs.front();
        if (auto *name = dynamic_cast<ui::LineEdit *>(dialog->find("dialog.new.name")))
            name->setText(job.fileName);
        if (auto *referer = dynamic_cast<ui::LineEdit *>(dialog->find("dialog.new.referer")))
            referer->setText(job.referer);
        if (auto *comment = dynamic_cast<ui::LineEdit *>(dialog->find("dialog.new.comment")))
            comment->setText(job.comment);
    }

    // Only the dialog owns the metadata. Its destruction also disarms the adapter.
    auto state = std::make_shared<Confirmation>(
        Confirmation{nuski::WeakRef(*dialog), reply.deadline, links, std::move(jobs)});
    auto &loop = host.app.loop();
    auto left = std::chrono::duration_cast<std::chrono::milliseconds>(reply.deadline -
                                                                      IpcBridge::Clock::now())
                    .count();
    auto timer = loop.addTimer(static_cast<int>(std::clamp<std::int64_t>(left - 100, 1, 90000)),
                               false, [window = nuski::WeakRef(host), weak = state->dialog] {
                                   window.invoke([&](auto &owner) {
                                       weak.invoke([&](auto &form) {
                                           if (!form.visible)
                                               return;
                                           closeMenus(owner);
                                           form.reject();
                                       });
                                   });
                               });
    controls::listen(*dialog, dialog->finished,
                     [this, state, &loop, timer, id = message.requestId,
                      finish = std::move(reply.finish)](ui::ModalDialog &, bool accepted) {
                         loop.cancelTimer(timer);
                         pending_.reset();
                         state->jobs.clear();
                         if (!accepted || !state->submitted) {
                             finish("Download not confirmed");
                             return;
                         }
                         confirmed_.push_back(id);
                         if (confirmed_.size() > 512)
                             confirmed_.pop_front();
                         finish({});
                     });
    pending_ = state;
}

void AppController::dispatch(WorkbenchWindow &host, const IpcBridge::Request &request,
                             IpcBridge::Reply reply) {
    const auto &message = request.message;
    if (message.action == Action::Ping) {
        host.raise();
        reply.finish({});
        return;
    }
    const auto prefs = settings();
    if (!request.cliDirectory && !prefs.browserCaptureEnabled) {
        reply.finish("Browser capture is disabled");
        return;
    }
    if (!request.cliDirectory &&
        std::find(confirmed_.begin(), confirmed_.end(), message.requestId) != confirmed_.end()) {
        reply.finish({});
        return;
    }
    auto jobs = jobRequests(request, prefs);
    if (jobs.empty()) {
        reply.finish("No downloads supplied");
        return;
    }
    if (!request.cliDirectory && prefs.confirmBrowserAdd) {
        host.raise();
        confirm(host, message, std::move(jobs), std::move(reply));
    } else {
        reply.finish(enqueue(engine_, jobs) ? "" : "Download rejected");
    }
}
} // namespace fractureget
