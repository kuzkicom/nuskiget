// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "core/batch_generator.h"
#include "core/pathsafe.h"
#include "core/redacting_log.h"
#include "core/url_utils.h"
#include "storage/catalog_store.h"
#include "storage/credential_vault.h"
#include "storage/disk_executor.h"
#include "storage/import_export.h"
#include "storage/motw.h"
#include "storage/sidecar_codec.h"

#include <nuski/core/crypto.h>
#include <nuski/core/unicode_norm.h>
#include <array>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>
#ifndef _WIN32
#include <sys/stat.h>
#include <sys/xattr.h>
#endif

namespace {
using namespace fractureget;
namespace fs = std::filesystem;
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error("Line " + std::to_string(__LINE__) + ": " #__VA_ARGS__);      \
    } while (false)

template <class F> void fails(F operation) {
    try {
        operation();
    } catch (const std::exception&) {
        return;
    }
    throw std::runtime_error("Expected failure");
}
struct Temp {
    fs::path path = fs::temp_directory_path() / ("fg-test-" + nuski::core::uuidV4());
    Temp() { CHECK(fs::create_directory(path)); }
    ~Temp() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};
std::string load(const fs::path& file) {
    std::ifstream stream(file, std::ios::binary);
    CHECK(stream);
    return {std::istreambuf_iterator<char>(stream), {}};
}

void testPaths(const fs::path& dir) {
    for (auto unsafe : {"..", ".", "../escape", "..\\escape", "/file", "file:stream", "file. ",
                        "\x01", "a\u202eb", "a\u2066b", "C:\\tmp", "a?b", "bad\xc0\xaf"}) {
        CHECK(!safeJoinPath(dir, unsafe));
        CHECK(safeJoinPath(dir, sanitizeFilename(unsafe)));
    }
    CHECK(sanitizeFilename(std::string("a\0b", 3)) == "ab");
    CHECK(sanitizeFilename("xyz\u202e.exe... ") == "xyz.exe");
    for (auto base :
         {"con", "PrN", "AuX", "NUL", "com¹", "COM²", "LpT³", "LPT1", "COM9", "com1 ", "NUL "}) {
        CHECK(!safeJoinPath(dir, base));
        CHECK(!safeJoinPath(dir, std::string(base) + ".tar.gz"));
    }
    CHECK(safeJoinPath(dir, "COM10.txt"));
    for (auto stem : {"CON  x", "COM1😀", "LPT¹😀", "NUL  y"}) {
        auto name = sanitizeFilename(std::string(stem) + "." + std::string(249, 'a'));
        CHECK(name.starts_with('_') && name.size() <= 255);
        CHECK(sanitizeFilename(name) == name && safeJoinPath(dir, name));
    }
    for (auto prefix : {"CON .", "CON.."}) {
        auto name = sanitizeFilename(std::string(prefix) + std::string(250, 'a'));
        CHECK(name == "_CON." + std::string(249, 'a'));
        CHECK(sanitizeFilename(name) == name && safeJoinPath(dir, name));
    }
    CHECK(dispositionFilename(
              "attachment; filename=\"a;b\"; filename*=UTF-8'en'%2E%2E%2Fcaf%C3%A9.pdf") ==
          "café.pdf");
    CHECK(dispositionFilename("attachment; filename*=ISO-8859-1''caf%E9") == "café");
    CHECK(dispositionFilename("attachment; filename=\"a;b\"; filename*=UTF-8''%zz") == "a;b");
    std::string longName(253, 'a');
    longName += "😀😀.zip";
    auto shortName = sanitizeFilename(longName);
    CHECK(shortName.size() <= 255 && shortName.ends_with(".zip") &&
          nuski::core::isValidUtf8(shortName));
    std::ofstream(dir / "Book.TXT") << "exists";
    std::ofstream(dir / "book (1).txt") << "exists";
    CHECK(availableFilename(dir, "book.txt").value() == "book (2).txt");
    CHECK(!safeJoinPath(dir, "book.txt/child"));
    Temp outside;
    auto link = dir / "link";
    std::ofstream(outside.path / "file") << "data";
    std::error_code ec;
    fs::create_symlink(outside.path / "file", link, ec);
#ifndef _WIN32
    CHECK(!ec);
#endif
    if (!ec) {
        CHECK(!safeJoinPath(dir, "link"));
        fails([&] { FileSink file(link, FileSink::Open::Resume); });
        auto alias = dir / "downloads";
        fs::create_directory_symlink(outside.path, alias);
        FileSink throughAlias(alias / "part.jc!");
        CHECK(throughAlias.path() == fs::canonical(outside.path) / "part.jc!");
        fs::create_symlink("file", outside.path / "linked");
        fails([&] { FileSink file(alias / "linked", FileSink::Open::Resume); });
    }
}

void testCore() {
    auto batch = BatchGenerator::expand("part(*)-(*)", "008", "011", 3);
    CHECK(batch &&
          batch.value() == std::vector<std::string>{"part008-008", "part009-009", "part010-010"});
    CHECK(BatchGenerator::expand("(*)", "a", "c").value().back() == "c");
    CHECK(BatchGenerator::expand("(*)", "X", "Z").value().front() == "X");
    CHECK(!BatchGenerator::expand("(*)", "A", "z"));
    CHECK(!BatchGenerator::expand("(*)", "9", "1"));
    CHECK(!BatchGenerator::expand("(*)", "1x", "4"));
    CHECK(!BatchGenerator::expand("none", "1", "4"));
    CHECK(!BatchGenerator::expand("(*)", "0", "10000", 2));
    CHECK(BatchGenerator::expand("(*)", "0", "9999").value().size() == 10000);
    CHECK(BatchGenerator::expand("(*)", "18446744073709551615", "18446744073709551615")
              .value()
              .size() == 1);
    CHECK(downloadUrl("HTTPS://name:secret@EXAMPLE.org:443/a")->toString() ==
          "https://example.org:443/a");
    CHECK(urlExtension("ftp://example.org/dir.x/a%2EZIP?ext=.html") == "zip");
    for (auto bad : {"file:///example", "javascript:bad", "http:///test", "https://host:65536",
                     "http://host:0"})
        CHECK(!downloadUrl(bad));
    LogEntry captured;
    RedactingLog sink([&](LogEntry e) { captured = std::move(e); });
    LogEntry entry;
    entry.message =
        "Authorization: Basic secret\r\n\tsecret\r\n> Proxy-Authorization: Bearer secret\n"
        "Cookie: id=secret; other=secret\nhttps://secret:secret@host/path?password=secret\nPASS "
        "secret\n{\"Password\":\"secret\"}";
    sink(entry);
    CHECK(captured.message.find("secret") == std::string::npos);
    CHECK(captured.message.find("https://host/path") != std::string::npos);
    for (char delimiter : std::string("\"',{}")) {
        auto line = std::string("https://host") + delimiter + "name@example.org";
        CHECK(redactLog(line) == line);
    }
    CHECK(redactLog(R"({"url":"https://a:b@host","other":"a@b"})") ==
          R"({"url":"https://host","other":"a@b"})");
}

void testVault() {
#ifdef __linux__
    // Use an isolated, nonexistent bus even when the desktop has a live keyring.
    auto bus = "unix:abstract=fg-test-" + nuski::core::uuidV4();
    CHECK(setenv("DBUS_SESSION_BUS_ADDRESS", bus.c_str(), 1) == 0);
    CHECK(setenv("SECRET_BACKEND", "service", 1) == 0);
#endif
    CredentialVault vault;
    fails([&] { vault.get(""); });
    fails([&] { vault.erase(std::string("x\0y", 3)); });
    fails([&] { vault.put("ref", std::string("x\0y", 3)); });
#ifdef __linux__
    using Storage = CredentialVault::Storage;
    CHECK(vault.put("ref", "first") == Storage::Session);
    CHECK(vault.get("ref") == "first");
    CHECK(vault.put("ref", "second") == Storage::Session);
    CHECK(vault.get("ref") == "second" && !vault.get("missing"));
    vault.erase("ref");
    vault.erase("ref");
    CHECK(!vault.get("ref"));
    CredentialVault readFirst;
    CHECK(!readFirst.get("missing"));
    CHECK(readFirst.put("ref", "") == Storage::Session && readFirst.get("ref") == "");
    CredentialVault eraseFirst;
    eraseFirst.erase("missing");
    CHECK(!eraseFirst.get("ref"));
#endif
}

void testFile(const fs::path& dir) {
    auto path = dir / "large.jc!";
    FileSink file(path);
    fails([&] { FileSink duplicate(path); });
    constexpr std::uint64_t pos = 5ULL << 30;
    file.resize(pos + 3);
    file.write(pos, "end");
    file.write(0, "beg");
    std::array<char, 5> b{};
    CHECK(file.read(pos, b) == 3 && std::string_view(b.data(), 3) == "end");
    CHECK(file.read(0, b) == 5 && std::string_view(b.data(), 3) == "beg");
    CHECK(file.size() == pos + 3);
    CHECK(file.read(pos + 3, b) == 0);
    fails([&] { file.write(UINT64_MAX, "x"); });
    file.resize(2048, true);
    file.resize(4096, true);
    file.resize(4096, true);
    CHECK(file.size() == 4096);
    file.setServerMtime(1600000000);
    file.sync();
    fails([&] { file.renameTo(dir / "Book.TXT"); });
    file.renameTo(dir / "done.zip");
    CHECK(!fs::exists(path) && fs::exists(file.path()));
    CHECK(load(dir / "Book.TXT") == "exists");
    markDownloaded(file, "https://name:secret@host/download?password=secret");
#ifdef _WIN32
    auto stream = file.path();
    CHECK(load(stream += L":Zone.Identifier").find("ZoneId=3") != std::string::npos);
#elif defined(__APPLE__)
    CHECK(getxattr(file.path().c_str(), "com.apple.quarantine", nullptr, 0, 0, 0) > 0);
#else
    struct stat status{};
    CHECK(!stat(file.path().c_str(), &status) && (status.st_mode & 0777) == 0644);
    CHECK(status.st_mtime == 1600000000);
    char attr[128];
    auto n = getxattr(file.path().c_str(), "user.xdg.origin.url", attr, sizeof attr);
    CHECK(n > 0 && std::string_view(attr, static_cast<size_t>(n)) == "https://host/download");
#endif
}

void testSidecar(const fs::path& dir) {
    auto path = dir / "partial.jc!";
    auto meta = dir / "partial.jc!.fgm";
    SidecarMeta m;
    m.totalBytes = 1024;
    m.etag = "strong";
    m.lastModified = "yesterday";
    {
        FileSink data(path);
        data.resize(1024);
        CHECK(!SidecarMeta::recover(data));
        m.sealed = {{0, 32}};
        CHECK(m.checkpoint(data) == 1);
        m.sealed = {{0, 64}, {100, 120}};
        CHECK(m.checkpoint(data) == 2);
        auto current = SidecarMeta::recover(data);
        CHECK(current && current->sequence == 2 && current->sealed == m.sealed &&
              current->etag == m.etag && current->lastModified == m.lastModified);
        CHECK(fs::file_size(meta) == 8192);
    }
    // Crash during the newer slot, then during the other slot.
    {
        FileSink damage(meta, FileSink::Open::Resume);
        damage.write(75, "bad");
        damage.sync();
    }
    FileSink data(path, FileSink::Open::Resume);
    auto old = SidecarMeta::recover(data);
    CHECK(old && old->sequence == 1 && old->sealed.front().end == 32);
    CHECK(m.checkpoint(data) == 2);
    CHECK(m.checkpoint(data) == 3);
    fs::resize_file(meta, 4190);
    CHECK(SidecarMeta::recover(data)->sequence == 2);
    m.sealed = {{0, 4}, {3, 8}};
    fails([&] { m.checkpoint(data); });
    m.sealed.clear();
    for (size_t i = 0; i < 256; ++i)
        m.sealed.push_back({2 * i, 2 * i + 1});
    CHECK(m.checkpoint(data) == 3);
    CHECK(SidecarMeta::recover(data)->sealed == m.sealed);
    m.sealed.push_back({512, 514});
    fails([&] { m.checkpoint(data); });
    data.resize(1);
    CHECK(!SidecarMeta::recover(data));
    fs::resize_file(meta, 0);
    CHECK(!SidecarMeta::recover(data));

    // Exercise the high-bit stream without requiring a filesystem of this size.
    constexpr auto boundary = std::uint64_t{1} << 56;
    m.totalBytes = INT64_MAX;
    m.sealed = {{5ULL << 30, (5ULL << 30) + 3}, {boundary - 1, boundary + 1}};
    for (std::uint64_t i = 2; i < 255; ++i)
        m.sealed.push_back({boundary + 2 * i, boundary + 2 * i + 1});
    m.sealed.push_back({INT64_MAX - 1, INT64_MAX});
    auto bytes = sidecar_codec::encode(m, boundary + 1);
    auto decoded = sidecar_codec::decode(bytes, 1, INT64_MAX);
    CHECK(decoded && decoded->sealed == m.sealed && decoded->sequence == boundary + 1);
    CHECK(!sidecar_codec::decode(bytes, 1, INT64_MAX - 1));
    CHECK(!sidecar_codec::decode(bytes, 0, INT64_MAX));
}

void testDisk(const fs::path& dir) {
    auto path = dir / "queued.jc!";
    std::string chunk(80000, 'x');
    std::future<std::string> hash;
    auto expected = nuski::core::sha256Hex("abc" + chunk);
    {
        DiskExecutor pool;
        auto file = pool.attach(std::make_unique<FileSink>(path));
        auto one = pool.submit(file, WriteTicket{1, 0, "abc"});
        auto two = pool.submit(file, WriteTicket{1, 3, chunk});
        auto revoked = pool.submit(file, RevokeBarrier{1, 0});
        auto stale = pool.submit(file, WriteTicket{1, 80003, "BAD"});
        CHECK(revoked.get().written == 80003 && one.get() == 3 && two.get() == 80003);
        fails([&] { stale.get(); });
        CHECK(pool.submit(file, RevokeBarrier{2, 450}).get().written == 450);
        CHECK(pool.submit(file, RollbackRead{1, "bcxx"}).get());
        CHECK(!pool.submit(file, RollbackRead{1, "bcxy"}).get());
        CHECK(!pool.submit(file, RollbackRead{80002, "xx"}).get());
        SidecarMeta m;
        m.sealed = {{0, 80003}};
        CHECK(pool.submit(file, CheckpointSync{m}).get() == 1);
        fails([&] { pool.sha256(file, "wrong").get(); });
        hash = pool.sha256(file, expected);
    }
    CHECK(hash.get() == expected);
    FileSink data(path, FileSink::Open::Resume);
    CHECK(data.size() == 80003 && SidecarMeta::recover(data)->sealed.front().end == 80003);
}

void testManyFiles(const fs::path& dir) {
    std::vector<std::future<Revoked>> barriers;
    std::vector<std::future<std::string>> hashes;
    constexpr std::size_t count = 12, rounds = 128;
    {
        DiskExecutor pool;
        std::array<DiskExecutor::Handle, count> files;
        for (size_t i = 0; i < count; ++i)
            files[i] = pool.attach(std::make_unique<FileSink>(dir / std::to_string(i)));
        for (size_t offset = 0; offset < rounds; ++offset)
            for (size_t i = 0; i < count; ++i)
                pool.submit(files[i],
                            WriteTicket{1, offset, std::string(1, static_cast<char>('A' + i))});
        for (auto& file : files) {
            barriers.push_back(pool.submit(file, RevokeBarrier{1, 0}));
            hashes.push_back(pool.sha256(file));
        }
        // Drop all caller handles and drain every pending queue on shutdown.
    }
    for (size_t i = 0; i < count; ++i) {
        CHECK(barriers[i].get().written == rounds);
        CHECK(hashes[i].get() ==
              nuski::core::sha256Hex(std::string(rounds, static_cast<char>('A' + i))));
    }
}

void testCatalog(const fs::path& dir) {
    auto db = dir / "catalog";
    auto exported = dir / "export.fgdb";
    FinalizeIntent intent{"one", "foo.jc!", "foo"};
    Catalog job{{"url", "https://host/file"}, {"status", "completed"}};
    {
        CatalogStore store(db, false);
        store.put({{"jobs/one", Catalog{{"url", "https://name:secret@HOST/file"}}}}).get();
        fails([&] { store.put({{"jobs/bad", Catalog{{"sessionCookies", "secret"}}}}).get(); });
        store.beginFinalize(intent).get();
        fails([&] { store.beginFinalize(intent).get(); });
    }
    CHECK(load(db / "catalog.wal").find("secret") == std::string::npos);
    {
        CatalogStore store(db, false);
        CHECK(store.pendingFinalizations().get() == std::vector<FinalizeIntent>{intent});
        store.finishFinalize("one", job).get();
        CHECK(store.pendingFinalizations().get().empty());
        Catalog rows;
        for (std::string key : {"settings", "categories", "rules", "proxies", "sites", "logins",
                                "favorites", "dock", "columns"})
            rows[key + "/main"] = Catalog{{"active", true}};
        store.put(rows).get();
        store.save(exported).get();
        CHECK(store.backupDaily().get());
        CHECK(!store.backupDaily().get());
        store.erase("jobs/one").get();
        store.put({{"settings/main", Catalog{{"active", false}}}}).get();
        store.merge(exported).get();
        auto merged = store.snapshot().get();
        CHECK(merged.size() == 10 && merged.at("jobs/one") == job &&
              merged.at("settings/main") != rows.at("settings/main"));
        store.open(exported).get();
        auto reopened = store.snapshot().get();
        CHECK(reopened.at("settings/main") == rows.at("settings/main"));
        fs::resize_file(exported, 15);
        fails([&] { store.open(exported).get(); });
        CHECK(store.snapshot().get() == reopened);
    }
    // Damage committed data with a later intact commit, forcing backup recovery.
    {
        FileSink wal(db / "catalog.wal", FileSink::Open::Resume);
        wal.write(0, "bad!");
        wal.sync();
    }
    {
        CatalogStore store(db);
        CHECK(store.snapshot().get().at("jobs/one") == job);
        CHECK(store.pendingFinalizations().get().empty());
    }
    auto automatic = dir / "auto";
    {
        CatalogStore store(automatic, false);
        store.put({{"jobs/one", job}}).get();
    }
    {
        CatalogStore store(automatic);
        CHECK(store.snapshot().get().contains("jobs/one"));
        CHECK(store.pendingFinalizations().get().empty());
        CHECK(!fs::exists(automatic / "daily.fgdb"));
        store.put({{"jobs/two", job}}).get();
        store.erase("jobs/one").get();
    }
    auto backup = ImportExport::openDatabase(automatic / "daily.fgdb");
    CHECK(backup.contains("jobs/one") && backup.contains("jobs/two"));

    // Deny a WAL append without relying on permissions or an actual full disk.
    auto interrupted = dir / "interrupted";
    {
        CatalogStore store(interrupted, false);
        store.put({{"jobs/one", job}}).get();
        auto wal = interrupted / "catalog.wal";
        auto saved = interrupted / "saved.wal";
        fs::rename(wal, saved);
        CHECK(fs::create_directory(wal));
        fails([&] { store.erase("jobs/one").get(); });
        CHECK(fs::remove(wal));
        fs::rename(saved, wal);
        store.put({{"jobs/two", job}}).get();
        CHECK(store.snapshot().get() == Catalog{{"jobs/one", job}, {"jobs/two", job}});
    }

    auto compact = dir / "compact";
    {
        CatalogStore store(compact, false);
        store.beginFinalize(intent).get();
        for (char c : std::string("abcd"))
            store.put({{"jobs/one", Catalog{{"comment", std::string(1024 * 1024, c)}}}}).get();
        CHECK(fs::file_size(compact / "catalog.wal") < 2 * 1024 * 1024);
    }
    {
        CatalogStore store(compact, false);
        CHECK(store.pendingFinalizations().get() == std::vector<FinalizeIntent>{intent});
        CHECK(store.snapshot().get().at("jobs/one") ==
              Catalog{{"comment", std::string(1024 * 1024, 'd')}});
    }
}

void testImport(const fs::path& dir) {
    using namespace ImportExport;
    CHECK(exportUrl("https://user:secret@host/a?%70assword=secret&k=v") == "https://host/a?k=v");
    CHECK(exportUrl("https://host/a?%E9=1") == "https://host/a?%E9=1");
    CHECK(exportUrl("https://host/a?%E9=1&%50asSwOrD=secret") == "https://host/a?%E9=1");
    auto external = dir / "external.fgdb";
    auto writeExternal = [&](std::string_view body) {
        std::ofstream(external, std::ios::binary) << "FGDB1\n"
                                                  << nuski::core::sha256Hex(body) << "\n"
                                                  << body;
    };
    writeExternal(R"({"jobs/one":{"url":"https://me:secret@HOST/?%70wd=secret&k=v"}})");
    CHECK(openDatabase(external).at("jobs/one") == Catalog{{"url", "https://host/?k=v"}});
    writeExternal(R"({"finalize/one":{}})");
    fails([&] { openDatabase(external); });
    writeExternal(R"({"jobs/one":{"password":"secret"}})");
    fails([&] { openDatabase(external); });
    fails([&] {
        saveDatabase(dir / "sensitive.fgdb", {{"jobs/one", Catalog{{"password", "secret"}}}});
    });
    CHECK(!fs::exists(dir / "sensitive.fgdb"));
    std::array<JobRecord, 1> jobs;
    jobs[0].url = "https://me:secret@HOST/a?a=b&%70assWord=secret&b=c";
    jobs[0].fileName = "<script>\"bad\"</script>";
    jobs[0].comment = "Tom & Jerry's";
    exportList(dir / "jobs.lst", jobs);
    CHECK(importList(dir / "jobs.lst") == std::vector<std::string>{"https://host/a?a=b&b=c"});
    exportReport(dir / "report.html", jobs);
    auto html = load(dir / "report.html");
    CHECK(html.find("<script>") == html.npos && html.find("secret") == html.npos);
    CHECK(html.find("https://host/a?a=b&amp;b=c") != html.npos);
    CHECK(html.find("&lt;script&gt;&quot;") != html.npos &&
          html.find("&amp; Jerry&#39;s") != html.npos);
    std::array<LogEntry, 1> logs;
    logs.front().message = "Cookie: secret";
    writeJobLog(dir / "job.log", logs);
    CHECK(load(dir / "job.log").find("secret") == std::string::npos);
    auto folder = dir / "local";
    fs::create_directories(folder / "nested");
    std::ofstream(folder / "a") << "123";
    std::ofstream(folder / "nested" / "b") << "123";
    auto imported = importLocal(std::array{folder, folder / "a"});
    CHECK(imported.size() == 2 && imported[0].completedBytes == 3 &&
          imported[1].status == JobStatus::Completed);
    exportReport(dir / "local.html", imported);
    CHECK(load(dir / "local.html").find("<td>a</td><td></td>") != std::string::npos);
}
} // namespace
int main() {
    try {
        Temp temp;
        testVault();
        testCore();
        testPaths(temp.path);
        testFile(temp.path);
        testSidecar(temp.path);
        testDisk(temp.path);
        testManyFiles(temp.path);
        testCatalog(temp.path);
        testImport(temp.path);
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
