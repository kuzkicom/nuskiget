// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <fg/types.h>
#include <map>
#include <span>
#include <string_view>

namespace fractureget {

class RulesEngine {
  public:
    static std::optional<CategoryId> category(std::span<const DownloadRule> rules,
                                              std::string_view host, std::string_view fileName);
    // Match the scheme, authority and case-sensitive path separately.
    static std::optional<LoginRule> login(std::span<const LoginRule> rules, std::string_view url);
};

// Share one instance across jobs. Pass the canonical host without port and a
// stable logical file key shared across redirects, mirrors and duplicate jobs.
class SiteManager {
  public:
    using Slot = std::uint64_t;
    SiteManager(std::size_t globalLimit, std::span<const SiteLimitRule> rules);
    [[nodiscard]] std::optional<Slot> acquire(std::string_view host, std::string_view fileKey);
    // Atomically retarget a reservation. Failure leaves the original slot held.
    [[nodiscard]] bool redirect(Slot slot, std::string_view host);
    [[nodiscard]] bool release(Slot slot);
    [[nodiscard]] std::size_t active() const { return slots_.size(); }

  private:
    struct Connection {
        std::string host;
        std::string file;
    };
    bool allowed(const std::string& host, std::string_view file, Slot exclude) const;
    std::size_t globalLimit_;
    Slot next_{1};
    std::map<std::string, SiteLimitRule> rules_;
    std::map<Slot, Connection> slots_;
};

} // namespace fractureget
