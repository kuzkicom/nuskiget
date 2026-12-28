// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "html_link_parser.h"
#include "internal.h"
#include <nuski/core/url.h>
#include <unordered_set>
namespace fractureget::net {
namespace {
using nuski::core::Url;
constexpr std::string_view spaces = " \t\n\r\f";
void skip(std::string_view &s) { s.remove_prefix(std::min(s.size(), s.find_first_not_of(spaces))); }
std::string decode(std::string_view s) {
    std::string out;
    while (!s.empty()) {
        if (s.starts_with("&amp;")) {
            out += '&';
            s.remove_prefix(5);
        } else if (s.starts_with("&#38;")) {
            out += '&';
            s.remove_prefix(5);
        } else if (s.starts_with("&quot;")) {
            out += "%22";
            s.remove_prefix(6);
        } else {
            if (s.front() == ' ')
                out += "%20";
            else
                out += s.front();
            s.remove_prefix(1);
        }
    }
    return out;
}
std::string attribute(std::string_view s, std::string_view wanted, bool stripSelfCloseSlash) {
    while (!s.empty()) {
        skip(s);
        if (s.empty())
            break;
        auto n = std::min(s.size(), s.find_first_of("= \t\r\n\f"));
        auto name = lower(s.substr(0, n));
        s.remove_prefix(n);
        skip(s);
        if (!s.starts_with('='))
            continue;
        s.remove_prefix(1);
        skip(s);
        if (s.empty())
            break;
        char q = s.front();
        bool quoted = q == '\'' || q == '"';
        if (quoted)
            s.remove_prefix(1);
        size_t end = quoted ? s.find(q) : s.find_first_of(spaces);
        if (name == wanted) {
            auto value = trim(s.substr(0, end));
            if (stripSelfCloseSlash && !quoted && end == s.npos && value.ends_with('/'))
                value.remove_suffix(1);
            return decode(value);
        }
        if (end == s.npos)
            break;
        s.remove_prefix(end + 1);
    }
    return {};
}
bool allowed(const Url &u) {
    auto scheme = lower(u.scheme);
    return !u.host.empty() && !u.userinfo &&
           (scheme == "http" || scheme == "https" || scheme == "ftp" || scheme == "ftps");
}
struct Link {
    Url url;
    size_t after{};
    bool tableRow{};
};
std::vector<Link> scan(std::string_view html, const Url &doc, bool index) {
    html = html.substr(0, 2 * 1024 * 1024);
    const auto folded = lower(html);
    auto base = doc;
    bool based = false, tableRow = false;
    std::vector<Link> out;
    size_t budget = 8 * 1024 * 1024;
    for (size_t i = 0; i < html.size() && out.size() < 10000;) {
        auto start = html.find('<', i);
        if (start == html.npos)
            break;
        if (html.substr(start, 4) == "<!--") {
            auto end = html.find("-->", start + 4);
            if (end == html.npos)
                break;
            i = end + 3;
            continue;
        }
        char quote = 0;
        i = start + 1;
        for (; i < html.size(); ++i) {
            char c = html[i];
            if (quote) {
                if (c == quote)
                    quote = 0;
            } else if (c == '"' || c == '\'')
                quote = c;
            else if (c == '>')
                break;
        }
        if (i == html.size())
            break;
        auto tag = html.substr(start + 1, i - start - 1);
        ++i;
        if (tag.size() > 8192)
            continue;
        auto n = std::min(tag.find_first_of(spaces), tag.size());
        auto name = lower(tag.substr(0, n));
        if (name == "script" || name == "style") {
            auto end = folded.find("</" + name, i);
            if (end == html.npos)
                break;
            i = end;
            continue;
        }
        if (name == "tr" || name == "/tr")
            tableRow = name == "tr";
        bool href = name == "a" || name == "base";
        if (!href &&
            (index || (name != "img" && name != "audio" && name != "video" && name != "source")))
            continue;
        auto value = attribute(tag.substr(n), href ? "href" : "src", !href);
        if (value.empty() || value.starts_with('#') || (index && value.starts_with('?')))
            continue;
        auto ref = Url::parse(value);
        if (!ref)
            continue;
        auto resolved = base.resolve(*ref);
        if (!allowed(resolved))
            continue;
        resolved.fragment.reset();
        auto length = resolved.toString().size();
        if (length > 8192)
            continue;
        if (name == "base") {
            if (!based) {
                base = std::move(resolved);
                based = true;
            }
        } else {
            if (length > budget)
                break;
            budget -= length;
            out.push_back({std::move(resolved), i, tableRow});
        }
    }
    return out;
}
bool matches(const Url &u, const LinkFilter &filter) {
    if (!filter.host.empty() && lower(u.host) != lower(filter.host))
        return false;
    if (filter.extensions.empty())
        return true;
    auto path = lower(u.path);
    for (const auto &ext : filter.extensions) {
        if (path.ends_with((ext.starts_with('.') ? "" : ".") + lower(ext)))
            return true;
    }
    return false;
}
// Read the size field from the text after an anchor in preformatted or table indexes.
void metadata(RemoteEntry &entry, std::string_view row, bool tableRow) {
    const auto folded = lower(row);
    auto end = folded.find("</a>");
    if (end == row.npos)
        return;
    row.remove_prefix(end + 4);
    auto tags = std::string_view(folded).substr(end + 4);
    auto limit = std::min(tags.find("</tr"), tags.find("<tr"));
    if (!tableRow)
        limit = std::min(limit, row.find('\n'));
    for (auto next = tags.find("<a"); next != tags.npos; next = tags.find("<a", next + 2)) {
        if (next + 2 < tags.size() && spaces.find(tags[next + 2]) != spaces.npos) {
            limit = std::min(limit, next);
            break;
        }
    }
    row = row.substr(0, limit);
    // Preserve cell boundaries so day and year numbers in a formatted date
    // cannot be mistaken for sizes. Preformatted indexes use individual words.
    std::string text;
    for (size_t i = 0; i < row.size();) {
        if (row[i] == '<') {
            auto close = row.find('>', i);
            if (close == row.npos)
                break;
            text += tags.substr(i).starts_with("</td") ? '\n' : ' ';
            i = close + 1;
        } else if (tags.substr(i).starts_with("&nbsp;")) {
            text += ' ';
            i += 6;
        } else {
            text += spaces.find(row[i]) != spaces.npos ? ' ' : row[i];
            ++i;
        }
    }
    std::string_view fields = text;
    auto separators = tableRow && fields.find('\n') != fields.npos ? "\n" : " ";
    while (!fields.empty()) {
        auto next = fields.find_first_of(separators);
        auto field = trim(fields.substr(0, next));
        fields.remove_prefix(next == fields.npos ? fields.size() : next + 1);
        if (field.empty() || field == "-")
            continue;
        auto size = field;
        if (size.ends_with('B'))
            size = trim(size.substr(0, size.size() - 1));
        uint64_t value{};
        if (!entry.directory && entry.size == kUnknownSize && number(size, value)) {
            entry.size = value;
            continue;
        }
        if (!entry.modified.empty())
            entry.modified += ' ';
        entry.modified += field;
    }
}
} // namespace
std::vector<std::string> HtmlLinkParser::links(std::string_view html, std::string_view url,
                                               const LinkFilter &filter) {
    if (url.size() > 8192)
        return {};
    auto doc = Url::parse(url);
    std::vector<std::string> result;
    if (!doc || !allowed(*doc))
        return result;
    std::unordered_set<std::string> seen;
    for (auto &link : scan(html, *doc, false)) {
        if (!matches(link.url, filter))
            continue;
        auto text = link.url.toString();
        if (seen.insert(text).second)
            result.push_back(std::move(text));
    }
    return result;
}
std::vector<RemoteEntry> HtmlLinkParser::autoindex(std::string_view html, std::string_view url) {
    std::vector<RemoteEntry> result;
    if (url.size() > 8192)
        return {};
    auto doc = Url::parse(url);
    if (!doc || !allowed(*doc))
        return result;
    if (!doc->path.ends_with('/'))
        doc->path += '/';
    std::unordered_set<std::string> seen;
    for (auto &link : scan(html, *doc, true)) {
        auto &u = link.url;
        if (lower(u.scheme) != lower(doc->scheme) || lower(u.host) != lower(doc->host) ||
            u.port != doc->port || !u.path.starts_with(doc->path))
            continue;
        std::string_view tail = std::string_view(u.path).substr(doc->path.size());
        RemoteEntry entry;
        entry.directory = tail.ends_with('/');
        if (entry.directory)
            tail.remove_suffix(1);
        auto name = Url::percentDecode(tail);
        if (!name || name->empty() || *name == ".." || *name == "." || !clean(*name) ||
            name->find_first_of("/\\") != name->npos || !seen.insert(*name).second)
            continue;
        entry.name = *name;
        entry.path = u.toString();
        metadata(entry, html.substr(link.after, 8192), link.tableRow);
        result.push_back(std::move(entry));
    }
    return result;
}
} // namespace fractureget::net
