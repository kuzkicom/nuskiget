// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "credential_vault.h"
#import <Foundation/Foundation.h>
#import <Security/Security.h>

namespace fractureget {
namespace {
NSMutableDictionary* queryFor(const std::string& ref) {
    NSString* key = [NSString stringWithUTF8String:ref.c_str()];
    if (!key) throw std::invalid_argument("Invalid keychain reference");
    return [NSMutableDictionary dictionaryWithObjectsAndKeys:(id)kSecClassGenericPassword,
                                                             (id)kSecClass, @"com.fractureget",
                                                             (id)kSecAttrService, key,
                                                             (id)kSecAttrAccount, nil];
}
void check(OSStatus status) {
    if (status != errSecSuccess)
        throw std::runtime_error("Keychain operation failed: " + std::to_string(status));
}
} // namespace
struct CredentialVault::Impl {};
CredentialVault::CredentialVault() = default;
CredentialVault::~CredentialVault() = default;
CredentialVault::Storage CredentialVault::put(const std::string& ref, const std::string& password) {
    validate(ref, password);
    @autoreleasepool {
        auto query = queryFor(ref);
        NSData* data = [NSData dataWithBytes:password.data() length:password.size()];
        NSDictionary* change = @{(id)kSecValueData : data};
        auto status = SecItemUpdate((CFDictionaryRef)query, (CFDictionaryRef)change);
        if (status == errSecItemNotFound) {
            [query addEntriesFromDictionary:change];
            status = SecItemAdd((CFDictionaryRef)query, nullptr);
        }
        check(status);
        return Storage::Persistent;
    }
}
std::optional<std::string> CredentialVault::get(const std::string& ref) {
    validate(ref);
    @autoreleasepool {
        auto query = queryFor(ref);
        [query setObject:@YES forKey:(id)kSecReturnData];
        CFTypeRef raw = nullptr;
        auto status = SecItemCopyMatching((CFDictionaryRef)query, &raw);
        if (status == errSecItemNotFound) return {};
        check(status);
        std::unique_ptr<const void, decltype(&CFRelease)> guard(raw, CFRelease);
        auto data = static_cast<CFDataRef>(raw);
        auto size = CFDataGetLength(data);
        if (!size) return std::string{};
        return std::string(reinterpret_cast<const char*>(CFDataGetBytePtr(data)),
                           static_cast<size_t>(size));
    }
}
void CredentialVault::erase(const std::string& ref) {
    validate(ref);
    @autoreleasepool {
        auto status = SecItemDelete((CFDictionaryRef)queryFor(ref));
        if (status != errSecItemNotFound) check(status);
    }
}
} // namespace fractureget
