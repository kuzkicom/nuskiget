// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "credential_vault.h"
#include <windows.h>
#include <wincred.h>
#include <system_error>

namespace fractureget {
namespace {
[[noreturn]] void fail(DWORD error) {
    throw std::system_error(static_cast<int>(error), std::system_category(), "Credential manager");
}
std::wstring target(const std::string& ref) {
    std::wstring name = L"FractureGet/";
    const auto prefix = name.size();
    const auto remaining = CRED_MAX_GENERIC_TARGET_NAME_LENGTH - prefix;
    // A UTF-16 code unit accounts for at most three UTF-8 bytes.
    if (ref.size() > 3 * remaining) fail(ERROR_INVALID_PARAMETER);
    const int bytes = static_cast<int>(ref.size());
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, ref.data(), bytes, nullptr, 0);
    if (!n) fail(GetLastError());
    if (static_cast<size_t>(n) > remaining) fail(ERROR_INVALID_PARAMETER);
    name.resize(prefix + static_cast<size_t>(n));
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, ref.data(), bytes, name.data() + prefix,
                             n))
        fail(GetLastError());
    return name;
}
} // namespace
struct CredentialVault::Impl {};
CredentialVault::CredentialVault() = default;
CredentialVault::~CredentialVault() = default;
CredentialVault::Storage CredentialVault::put(const std::string& ref, const std::string& password) {
    validate(ref, password);
    auto name = target(ref);
    if (password.size() > CRED_MAX_CREDENTIAL_BLOB_SIZE) fail(ERROR_INVALID_PARAMETER);
    CREDENTIALW c{};
    c.Type = CRED_TYPE_GENERIC;
    c.TargetName = name.data();
    c.CredentialBlobSize = static_cast<DWORD>(password.size());
    c.CredentialBlob = reinterpret_cast<LPBYTE>(const_cast<char*>(password.data()));
    c.Persist = CRED_PERSIST_LOCAL_MACHINE;
    if (!CredWriteW(&c, 0)) fail(GetLastError());
    return Storage::Persistent;
}
std::optional<std::string> CredentialVault::get(const std::string& ref) {
    validate(ref);
    PCREDENTIALW raw = nullptr;
    if (!CredReadW(target(ref).c_str(), CRED_TYPE_GENERIC, 0, &raw)) {
        auto error = GetLastError();
        if (error == ERROR_NOT_FOUND) return {};
        fail(error);
    }
    std::unique_ptr<CREDENTIALW, decltype(&CredFree)> entry(raw, CredFree);
    if (!entry->CredentialBlobSize) return std::string{};
    return std::string(reinterpret_cast<const char*>(entry->CredentialBlob),
                       entry->CredentialBlobSize);
}
void CredentialVault::erase(const std::string& ref) {
    validate(ref);
    if (!CredDeleteW(target(ref).c_str(), CRED_TYPE_GENERIC, 0)) {
        auto error = GetLastError();
        if (error != ERROR_NOT_FOUND) fail(error);
    }
}
} // namespace fractureget
