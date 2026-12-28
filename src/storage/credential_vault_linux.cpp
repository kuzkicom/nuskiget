// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "credential_vault.h"
#include <bit>
#include <cstdlib>
#include <dlfcn.h>
#include <map>

namespace fractureget {
namespace secret_abi {
// Stable libsecret-1 ABI. The schema has one string attribute.
struct Attribute {
    const char* name;
    int type;
};
struct Schema {
    const char* name;
    int flags;
    Attribute attributes[32];
    int reserved;
    void* padding[7];
};
constexpr Schema schema{"com.fractureget.Password", 0, {{"reference", 0}}, 0, {}};
struct GError;
struct Cancellable;
} // namespace secret_abi
using namespace secret_abi;
struct CredentialVault::Impl {
    // GLib keeps registered types and callbacks beyond a vault's lifetime.
    static bool hasDbusSession() noexcept {
        const char* bus = std::getenv("DBUS_SESSION_BUS_ADDRESS");
        return bus != nullptr && bus[0] != '\0';
    }
    static void* library() {
        if (!hasDbusSession()) return nullptr;
        static void* const handle = dlopen("libsecret-1.so.0", RTLD_NOW | RTLD_LOCAL);
        return handle;
    }
    template <class T> T symbol(const char* name) {
        auto lib = library();
        return lib ? std::bit_cast<T>(dlsym(lib, name)) : nullptr;
    }
    using Write = int (*)(const Schema*, const char*, const char*, const char*, Cancellable*,
                          GError**, ...);
    using Read = char* (*)(const Schema*, Cancellable*, GError**, ...);
    using Clear = int (*)(const Schema*, Cancellable*, GError**, ...);
    Write write = symbol<Write>("secret_password_store_sync");
    Read read = symbol<Read>("secret_password_lookup_sync");
    Clear clear = symbol<Clear>("secret_password_clear_sync");
    using Free = void (*)(char*);
    Free release = symbol<Free>("secret_password_free");
    using ErrorFree = void (*)(GError*);
    ErrorFree releaseError = symbol<ErrorFree>("g_error_free");
    bool available = write && read && clear && release && releaseError;
    std::map<std::string, std::string> session;
    ~Impl() {
        for (auto& [k, v] : session) {
            volatile char* p = v.data();
            for (std::size_t i = 0; i < v.size(); ++i) p[i] = 0;
        }
    }
    void fallback(GError* error) {
        if (error) releaseError(error);
        available = false;
    }
};
CredentialVault::CredentialVault() : impl_(std::make_unique<Impl>()) {}
CredentialVault::~CredentialVault() = default;
CredentialVault::Storage CredentialVault::put(const std::string& ref, const std::string& password) {
    validate(ref, password);
    auto& v = *impl_;
    if (v.available) {
        GError* error = nullptr;
        if (v.write(&schema, nullptr, "FractureGet", password.c_str(), nullptr, &error, "reference",
                    ref.c_str(), static_cast<const char*>(nullptr)))
            return Storage::Persistent;
        v.fallback(error);
    }
    v.session[ref] = password;
    return Storage::Session;
}
std::optional<std::string> CredentialVault::get(const std::string& ref) {
    validate(ref);
    auto& v = *impl_;
    if (auto it = v.session.find(ref); it != v.session.end()) return it->second;
    if (!v.available) return {};
    GError* error = nullptr;
    std::unique_ptr<char, Impl::Free> text(v.read(&schema, nullptr, &error, "reference",
                                                  ref.c_str(), static_cast<const char*>(nullptr)),
                                           v.release);
    if (error) {
        v.fallback(error);
        return {};
    }
    if (text) return std::string(text.get());
    return {};
}
void CredentialVault::erase(const std::string& ref) {
    validate(ref);
    auto& v = *impl_;
    v.session.erase(ref);
    if (!v.available) return;
    GError* error = nullptr;
    v.clear(&schema, nullptr, &error, "reference", ref.c_str(), static_cast<const char*>(nullptr));
    if (error) v.fallback(error);
}
} // namespace fractureget
