// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <memory>
#include <optional>
#include <string>
#include <stdexcept>

namespace fractureget {
// Instantiate and use on the same background thread. The returned storage
// type lets callers warn when credentials will disappear on exit.
class CredentialVault {
  public:
    enum class Storage { Persistent, Session };
    CredentialVault();
    ~CredentialVault();
    Storage put(const std::string& ref, const std::string& password);
    std::optional<std::string> get(const std::string& ref);
    void erase(const std::string& ref);

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    static void validate(const std::string& ref, const std::string& value = {}) {
        if (ref.empty() || ref.find('\0') != ref.npos || value.find('\0') != value.npos)
            throw std::invalid_argument("Invalid credential");
    }
};
} // namespace fractureget
