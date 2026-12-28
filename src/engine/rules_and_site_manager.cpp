// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "rules_and_site_manager.h"

namespace fractureget {
namespace {
std::string lower(std::string_view value) {
    std::string result(value);
    for (char& c : result) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return result;
}

std::string hostKey(std::string_view host) {
    if (host.ends_with('.')) host.remove_suffix(1);
    return lower(host);
}

bool wildcard(std::string_view pattern, std::string_view value, bool allowQuestion = true) {
    std::size_t p = 0, v = 0, star = pattern.npos, retry = 0;
    while (v < value.size()) {
        if (p < pattern.size() && pattern[p] == '*') {
            star = p++;
            retry = v;
        } else if (p < pattern.size() &&
                   ((allowQuestion && pattern[p] == '?') || pattern[p] == value[v])) {
            ++p;
            ++v;
        } else if (star != pattern.npos) {
            p = star + 1;
            v = ++retry;
        } else
            return false;
    }
    return pattern.find_first_not_of('*', p) == pattern.npos;
}

std::string_view trim(std::string_view value) {
    constexpr std::string_view whitespace = " \t\r\n\f\v";
    const auto first = value.find_first_not_of(whitespace);
    if (first == value.npos) return {};
    return value.substr(first, value.find_last_not_of(whitespace) - first + 1);
}

bool extensionMatches(std::string_view patterns, std::string_view file) {
    patterns = trim(patterns);
    if (patterns.empty()) return true;
    while (!patterns.empty()) {
        const auto pos = patterns.find(';');
        auto ext = trim(patterns.substr(0, pos));
        if (ext == "*" || ext == "*.*") return true;
        if (ext.starts_with("*."))
            ext.remove_prefix(2);
        else if (ext.starts_with('.'))
            ext.remove_prefix(1);
        if (!ext.empty() && file.size() > ext.size() && file.ends_with(ext) &&
            file[file.size() - ext.size() - 1] == '.')
            return true;
        if (pos == patterns.npos) break;
        patterns.remove_prefix(pos + 1);
    }
    return false;
}

struct UrlParts {
    std::string scheme;
    std::string authority;
    std::string path;
};

std::optional<UrlParts> splitUrl(std::string_view url) {
    const auto pos = url.find("://");
    if (!pos || pos == url.npos || url.find_first_of("\\ \r\n\t") != url.npos ||
        url.find('\0') != url.npos)
        return {};
    auto scheme = lower(url.substr(0, pos));
    url.remove_prefix(pos + 3);
    auto authority = url.substr(0, url.find_first_of("/?#"));
    if (authority.empty() || authority.find('@') != url.npos) return {};
    url.remove_prefix(authority.size());
    UrlParts parts{scheme, lower(authority), {}};
    if (!url.starts_with('/')) parts.path = "/";
    parts.path.append(url);
    return parts;
}
} // namespace

std::optional<CategoryId> RulesEngine::category(std::span<const DownloadRule> rules,
                                                std::string_view host, std::string_view fileName) {
    const auto key = hostKey(host);
    const auto file = lower(fileName.substr(0, fileName.find_first_of("?#")));
    for (const auto& rule : rules) {
        if (!rule.enabled || rule.targetCategoryId.empty()) continue;
        const auto pattern = lower(rule.hostPattern);
        const bool match = pattern.find_first_of("*?") == pattern.npos ? key.find(pattern) != key.npos
                                                                       : wildcard(pattern, key);
        if (match && extensionMatches(lower(rule.extensionPattern), file)) return rule.targetCategoryId;
    }
    return {};
}

std::optional<LoginRule> RulesEngine::login(std::span<const LoginRule> rules, std::string_view url) {
    const auto target = splitUrl(url);
    if (!target) return {};
    for (const auto& rule : rules) {
        const auto mask = splitUrl(rule.urlMask);
        if (mask && wildcard(mask->scheme, target->scheme, false) &&
            wildcard(mask->authority, target->authority, false) &&
            wildcard(mask->path, target->path, false))
            return rule;
    }
    return {};
}

SiteManager::SiteManager(std::size_t globalLimit, std::span<const SiteLimitRule> rules)
    : globalLimit_(globalLimit) {
    for (const auto& rule : rules)
        rules_[hostKey(rule.host)] = rule;
}

bool SiteManager::allowed(const std::string& host, std::string_view file, Slot exclude) const {
    if (host.empty() || file.empty()) return false;
    const auto rule = rules_.find(host);
    const bool single = rule != rules_.end() && rule->second.oneConnectionPerFile;
    std::size_t count = 0;
    for (const auto& [id, conn] : slots_) {
        if (id == exclude) continue;
        if (conn.host == host) ++count;
        if (conn.file == file) {
            const auto other = rules_.find(conn.host);
            if (single || (other != rules_.end() && other->second.oneConnectionPerFile)) return false;
        }
    }
    return rule == rules_.end() || !rule->second.maxConnections || count < rule->second.maxConnections;
}

std::optional<SiteManager::Slot> SiteManager::acquire(std::string_view host, std::string_view fileKey) {
    const auto key = hostKey(host);
    if (!next_ || slots_.size() >= globalLimit_ || !allowed(key, fileKey, 0)) return {};
    const auto id = next_++;
    slots_.emplace(id, Connection{key, std::string(fileKey)});
    return id;
}

bool SiteManager::redirect(Slot slot, std::string_view host) {
    const auto it = slots_.find(slot);
    const auto key = hostKey(host);
    if (it == slots_.end() || !allowed(key, it->second.file, slot)) return false;
    it->second.host = key;
    return true;
}

bool SiteManager::release(Slot slot) { return slots_.erase(slot) != 0; }
} // namespace fractureget
