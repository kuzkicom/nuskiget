// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "import_export.h"
#include "core/redacting_log.h"
#include "core/url_utils.h"

#include <nuski/core/crypto.h>
#include <nuski/core/fs.h>
#include <algorithm>
#include <fstream>
#include <set>
#include <stdexcept>

namespace fractureget::ImportExport {
namespace fs = std::filesystem;
namespace {
constexpr size_t limit = 128 * 1024 * 1024;
void save(const fs::path& file, std::string_view data) {
    std::string error;
    if (!nuski::core::AtomicFile::write(file, data, &error, true)) throw std::runtime_error(error);
}

std::string load(const fs::path& file) {
    auto size = fs::file_size(file);
    if (size > limit) throw std::length_error("Import too large");
    std::ifstream stream(file, std::ios::binary);
    std::string data(static_cast<size_t>(size), '\0');
    if (!stream.read(data.data(), static_cast<std::streamsize>(size)))
        throw std::runtime_error("Import failed");
    return data;
}

std::string escape(std::string_view text) {
    std::string out;
    for (auto c : text) {
        switch (c) {
        case '&':
            out += "&amp;";
            break;
        case '<':
            out += "&lt;";
            break;
        case '>':
            out += "&gt;";
            break;
        case '"':
            out += "&quot;";
            break;
        case '\'':
            out += "&#39;";
            break;
        default:
            out += c;
        }
    }
    return out;
}

std::string utf8(const fs::path& path) {
    auto text = path.u8string();
    return std::string(reinterpret_cast<const char*>(text.data()), text.size());
}
} // namespace

std::string exportUrl(std::string_view text) {
    auto url = downloadUrl(text);
    if (!url) throw std::invalid_argument("Unsupported download URL");
    auto params = url->queryParams();
    auto sensitive = [](const auto& param) {
        // Percent-decoded keys can contain arbitrary bytes.
        auto name = param.key;
        for (char& c : name)
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 'a' - 'A');
        return name == "password" || name == "pass" || name == "passwd" || name == "pwd" ||
               name == "cookie" || name == "authorization" || name == "proxy-authorization";
    };
    if (std::erase_if(params, sensitive)) url->setQueryParams(params);
    return url->toString();
}

// A portable snapshot, independently checksummed so a torn export can never
// be mistaken for a valid empty catalog by WAL tail recovery.
void saveDatabase(const fs::path& file, Catalog rows) {
    prepareRows(rows);
    auto body = nuski::core::JsonValue(std::move(rows)).serialize();
    auto data = "FGDB1\n" + nuski::core::sha256Hex(body) + "\n" + body;
    if (data.size() > limit) throw std::length_error("Catalog export too large");
    save(file, data);
}

Catalog openDatabase(const fs::path& file) {
    auto data = load(file);
    if (data.size() < 71 || !data.starts_with("FGDB1\n") || data[70] != '\n')
        throw std::runtime_error("Invalid database");
    auto body = std::string_view(data).substr(71);
    if (nuski::core::sha256Hex(body) != data.substr(6, 64))
        throw std::runtime_error("Damaged database");
    auto json = nuski::core::JsonValue::parse(body, {.rejectDuplicateKeys = true});
    if (!json || !json->getIf<Catalog>()) throw std::runtime_error("Invalid catalog");
    auto& rows = *json->getIf<Catalog>();
    prepareRows(rows);
    return std::move(rows);
}

std::vector<std::string> importList(const fs::path& file) {
    auto data = load(file);
    std::string_view text = data;
    if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);
    std::vector<std::string> urls;
    while (!text.empty()) {
        auto end = text.find('\n');
        auto line = text.substr(0, end);
        auto start = line.find_first_not_of(" \t\r");
        if (start != line.npos && line[start] != '#') {
            urls.push_back(
                exportUrl(line.substr(start, line.find_last_not_of(" \t\r") - start + 1)));
        }
        if (end == text.npos) break;
        text.remove_prefix(end + 1);
    }
    return urls;
}
void exportList(const fs::path& file, std::span<const JobRecord> jobs) {
    std::string data;
    for (const auto& job : jobs)
        data += exportUrl(job.url) + "\r\n";
    save(file, data);
}
void exportReport(const fs::path& file, std::span<const JobRecord> jobs) {
    std::string html = "<!doctype html><html><head><meta charset=\"utf-8\"><title>FractureGet "
                       "downloads</title></head>"
                       "<body><h1>FractureGet "
                       "downloads</h1><table><thead><tr><th>File</th><th>URL</th><th>Bytes</"
                       "th><th>Comment</th></tr></thead><tbody>";
    for (const auto& job : jobs) {
        auto url = job.url.empty() ? std::string{} : exportUrl(job.url);
        html += "<tr><td>" + escape(job.fileName) + "</td><td>" + escape(url) + "</td><td>" +
                std::to_string(job.completedBytes) + "</td><td>" + escape(job.comment) +
                "</td></tr>\n";
    }
    save(file, html + "</tbody></table></body></html>\n");
}
void writeJobLog(const fs::path& file, std::span<const LogEntry> entries) {
    std::string log;
    for (const auto& entry : entries)
        log += std::to_string(entry.timestampMs) + " [" + std::to_string(entry.jetIndex) + "] " +
               redactLog(entry.message) + "\n";
    save(file, log);
}
std::vector<JobRecord> importLocal(std::span<const fs::path> paths) {
    std::set<fs::path> files;
    for (const auto& path : paths) {
        auto type = fs::symlink_status(path);
        if (fs::is_regular_file(type)) files.insert(fs::canonical(path));
        if (fs::is_directory(type)) {
            for (auto& entry : fs::recursive_directory_iterator(path)) {
                if (fs::is_regular_file(entry.symlink_status()))
                    files.insert(fs::canonical(entry.path()));
            }
        }
    }
    std::vector<JobRecord> jobs;
    for (const auto& file : files) {
        JobRecord job;
        job.id = nuski::core::uuidV4();
        job.fileName = utf8(file.filename());
        job.saveDir = utf8(file.parent_path());
        job.completedBytes = job.totalBytes = fs::file_size(file);
        job.status = JobStatus::Completed;
        job.queueOrder = jobs.size();
        jobs.push_back(std::move(job));
    }
    return jobs;
}
} // namespace fractureget::ImportExport
