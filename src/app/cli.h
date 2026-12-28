// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include "core/url_utils.h"
#include "nmhost/nmhost_framing.h"
#include "storage/import_export.h"
#include <filesystem>
#include <charconv>
#include <stdexcept>

namespace fractureget::cli {
namespace fs = std::filesystem;
inline std::string utf8(const fs::path &path) {
    auto bytes = path.u8string();
    return {reinterpret_cast<const char *>(bytes.data()), bytes.size()};
}

enum class Mode { Desktop, Download, Audit, Agent, Screenshots, Help, Version };
struct Options {
    Mode mode = Mode::Desktop;
    fs::path data, endpoint, screenshots;
    std::vector<std::string> urls;
    std::string directory;
    bool minimized = false;
    bool portable = false;
    std::string checksum, filename, collection;
    unsigned connections{}, limit{};
};

constexpr auto usage =
    "Usage: fractureget [--data-dir PATH] [--endpoint PATH] [--minimized]\n"
    "       [--add-url URL] [--save-dir DIR] [--import-list PATH] [url] [save_dir]\n"
    "       [--headless-audit | --agent-stdio | --capture-screenshots DIR]\n"
    "       [--portable] [--download --sha256 HEX --output-name NAME]\n"
    "       [--connections N] [--limit-kib N] [--collection NAME]\n"
    "       [--help] [--version]\n";

inline fs::path fromUtf8(std::string_view text) {
    return fs::path(
        std::u8string_view(reinterpret_cast<const char8_t *>(text.data()), text.size()));
}

inline Options parse(const std::vector<std::string> &args) {
    Options options;
    auto setMode = [&](Mode mode) {
        if (options.mode != Mode::Desktop)
            throw std::invalid_argument("Choose one application mode");
        options.mode = mode;
    };
    auto saveTo = [&](const std::string &dir) {
        if (!options.directory.empty() || dir.empty())
            throw std::invalid_argument("Expected one download directory");
        options.directory = utf8(fs::absolute(fromUtf8(dir)));
    };
    auto addUrl = [&](const std::string &text) {
        auto url = downloadUrl(text);
        if (!url || !nmhost::validTransportUrl(url->toString()))
            throw std::invalid_argument("Invalid download URL");
        options.urls.push_back(url->toString());
    };
    for (std::size_t i = 0; i < args.size(); ++i) {
        const auto &arg = args[i];
        auto value = [&]() -> const std::string & {
            if (++i == args.size() || args[i].empty() || args[i].starts_with("--"))
                throw std::invalid_argument("Missing value for " + arg);
            return args[i];
        };
        auto number = [&](unsigned max) {
            auto text = value();
            unsigned n{};
            auto [p, ec] = std::from_chars(text.data(), text.data() + text.size(), n);
            if (ec != std::errc{} || p != text.data() + text.size() || !n || n > max)
                throw std::invalid_argument("Invalid value for " + arg);
            return n;
        };
        if (arg == "--portable")
            options.portable = true;
        else if (arg == "--download")
            setMode(Mode::Download);
        else if (arg == "--sha256")
            options.checksum = value();
        else if (arg == "--output-name")
            options.filename = value();
        else if (arg == "--connections")
            options.connections = number(10);
        else if (arg == "--limit-kib")
            options.limit = number(10000000);
        else if (arg == "--collection")
            options.collection = value();
        else if (arg == "--help")
            setMode(Mode::Help);
        else if (arg == "--version")
            setMode(Mode::Version);
        else if (arg == "--data-dir")
            options.data = fromUtf8(value());
        else if (arg == "--endpoint")
            options.endpoint = fromUtf8(value());
        else if (arg == "--minimized")
            options.minimized = true;
        else if (arg == "--headless-audit")
            setMode(Mode::Audit);
        else if (arg == "--agent-stdio")
            setMode(Mode::Agent);
        else if (arg == "--capture-screenshots") {
            setMode(Mode::Screenshots);
            options.screenshots = fromUtf8(value());
        } else if (arg == "--save-dir")
            saveTo(value());
        else if (arg == "--import-list") {
            auto list = ImportExport::importList(fromUtf8(value()));
            if (list.empty())
                throw std::invalid_argument("No URLs in import list");
            for (const auto &url : list)
                addUrl(url);
        } else if (arg == "--add-url")
            addUrl(value());
        else if (arg.starts_with('-'))
            throw std::invalid_argument("Unknown option");
        else if (options.urls.empty() || arg.find("://") != std::string::npos)
            addUrl(arg);
        else
            saveTo(arg);
    }
    if (!options.checksum.empty() &&
        (options.checksum.size() != 64 ||
         options.checksum.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos))
        throw std::invalid_argument("Expected a 64-digit SHA-256 digest");
    if (options.mode != Mode::Download &&
        (options.connections || options.limit || !options.collection.empty() ||
         !options.filename.empty() || !options.checksum.empty()))
        throw std::invalid_argument("Transfer flags require --download");
    if (options.mode == Mode::Download && options.urls.empty())
        throw std::invalid_argument("--download requires at least one URL");
    if (options.urls.size() != 1 && (!options.checksum.empty() || !options.filename.empty()))
        throw std::invalid_argument("Output name and checksum require a single URL");
    if (options.portable && !options.data.empty())
        throw std::invalid_argument("Choose --portable or --data-dir");
    return options;
}
} // namespace fractureget::cli
