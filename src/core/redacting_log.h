// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <fg/types.h>
#include <functional>
#include <string_view>

namespace fractureget {
std::string redactLog(std::string_view text);
class RedactingLog {
  public:
    explicit RedactingLog(std::function<void(LogEntry)> sink);
    void operator()(LogEntry entry) const;

  private:
    std::function<void(LogEntry)> sink_;
};
} // namespace fractureget
