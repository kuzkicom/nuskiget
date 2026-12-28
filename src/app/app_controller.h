// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include "forwarding_engine.h"
#include "ipc_bridge.h"
#include <deque>
#include <memory>

namespace fractureget {
class WorkbenchWindow;

// UI-thread adapter. Like the engine, this must outlive all Workbench sessions.
class AppController final : public ForwardingEngine {
  public:
    using ForwardingEngine::ForwardingEngine;
    void dispatch(WorkbenchWindow &host, const IpcBridge::Request &request, IpcBridge::Reply reply);
    Result<JobId> addJob(const AddJobRequest &job) override;
    Result<std::vector<JobId>> addBatchJobs(const std::vector<AddJobRequest> &jobs) override;

  private:
    struct Confirmation;
    std::weak_ptr<Confirmation> pending_;
    std::deque<std::string> confirmed_;
    void confirm(WorkbenchWindow &host, const nmhost::ValidatedRequest &message,
                 std::vector<AddJobRequest> jobs, IpcBridge::Reply reply);
};
} // namespace fractureget
