// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "catalog_store.h"
#include "import_export.h"
#include "core/redacting_log.h"
#include "core/url_utils.h"

#include <nuski/core/fs.h>
#include <nuski/core/file_lock.h>
#include <nuski/core/unicode_norm.h>
#include <nuski/store/store.h>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <stdexcept>
#include <thread>

namespace fractureget {
namespace fs = std::filesystem;
using nuski::core::JsonValue;
using nuski::store::Store;
using nuski::store::Transaction;
namespace {
constexpr std::string_view journal = "finalize/";
void checkKey(std::string_view key) {
    constexpr std::string_view collections[] = {"jobs",  "categories", "rules",     "proxies",
                                                "sites", "logins",     "favorites", "settings",
                                                "dock",  "columns"};
    auto split = key.find('/');
    if (split == key.npos || split + 1 == key.size() || key.find('\0') != key.npos ||
        !nuski::core::isValidUtf8(key) ||
        std::find(std::begin(collections), std::end(collections), key.substr(0, split)) ==
            std::end(collections))
        throw std::invalid_argument("Invalid catalog key");
}
void scrub(JsonValue& value, unsigned depth = 0) {
    if (depth >= 64) throw std::invalid_argument("Catalog row too deep");
    if (auto text = value.getIf<std::string>()) {
        if (auto url = downloadUrl(*text))
            *text = ImportExport::exportUrl(*text);
        else if (text->find("://") != text->npos)
            *text = redactLog(*text);
    } else if (auto array = value.getIf<JsonValue::Array>()) {
        for (auto& child : *array)
            scrub(child, depth + 1);
    } else if (auto object = value.getIf<Catalog>()) {
        for (auto& [name, child] : *object) {
            auto key = nuski::core::caseFold(name);
            if (key == "sessioncookies" || key == "cookie" || key == "cookies" ||
                key == "password" || key == "authorization" || key == "proxy-authorization" ||
                key == "passwd")
                throw std::invalid_argument("Use an opaque vault reference");
            scrub(child, depth + 1);
        }
    }
}
} // namespace
void ImportExport::prepareRows(Catalog& rows) {
    for (auto& [key, value] : rows) {
        checkKey(key);
        if (!value.getIf<Catalog>()) throw std::invalid_argument("Expected a catalog object");
        scrub(value);
    }
}
namespace {
void addPreparedRows(Transaction& tx, const Catalog& rows) {
    for (auto& [key, value] : rows)
        tx.putJson(key, value);
}
Catalog records(Store& store) {
    auto rows = store.snapshot().jsonPrefix("");
    std::erase_if(rows, [](const auto& row) { return row.first.starts_with(journal); });
    return rows;
}
std::string intentKey(const std::string& id) {
    checkKey("jobs/" + id);
    return std::string(journal) + id;
}
std::string field(const Catalog& doc, const char* key) {
    auto text = doc.at(key).getIf<std::string>();
    if (!text) throw std::runtime_error("Damaged finalization journal");
    return *text;
}
constexpr auto marker = "catalog-version";
std::unique_ptr<Store> openStore(const fs::path& wal, const fs::path& backup) {
    const bool fresh = !fs::exists(wal) || fs::file_size(wal) == 0;
    try {
        auto store = std::make_unique<Store>(wal);
        auto version = store->snapshot().get(marker);
        if (version) {
            if (*version != "1") throw std::runtime_error("Unsupported catalog version");
            return store;
        }
        if (fresh && !fs::exists(backup)) {
            store->commit(Transaction{}.put(marker, "1"));
            return store;
        }
    } catch (const std::runtime_error& e) {
        // Lock contention and other I/O errors must never trigger replacement.
        std::string_view reason = e.what();
        if (reason != "Corrupt store WAL" && reason != "Incomplete checkpoint") throw;
    }
    Transaction restore;
    addPreparedRows(restore, ImportExport::openDatabase(backup));
    restore.put(marker, "1");
    auto damaged = wal;
    damaged += ".corrupt-" + nuski::core::uuidV4();
    fs::rename(wal, damaged);
    auto store = std::make_unique<Store>(wal);
    store->commit(restore);
    return store;
}
} // namespace

struct CatalogStore::Worker {
    using Task = std::packaged_task<void()>;
    fs::path dir, wal, backup;
    std::chrono::system_clock::time_point nextBackup{};
    static constexpr std::uintmax_t checkpointInterval = 4 * 1024 * 1024;
    std::uintmax_t checkpointSize = 0;
    bool automatic;
    std::mutex mutex;
    std::condition_variable cv;
    std::deque<Task> tasks;
    bool stopping = false;
    std::unique_ptr<Store> store;
    std::exception_ptr failure;
    std::thread thread;

    Worker(fs::path path, bool daily)
        : dir(std::move(path)), automatic(daily), thread([this] { run(); }) {}
    ~Worker() {
        {
            std::lock_guard lock(mutex);
            stopping = true;
        }
        cv.notify_one();
        thread.join();
    }

    template <class Fn> auto enqueue(Fn fn) {
        std::packaged_task<std::invoke_result_t<Fn, Store&>()> task(
            [this, fn = std::move(fn)]() mutable {
                if (failure) std::rethrow_exception(failure);
                // Replay the WAL before any subsequent read or write. A failed
                // commit may already be durable, so never retry its transaction.
                if (!store) store = openStore(wal, backup);
                return fn(*store);
            });
        auto result = task.get_future();
        {
            std::lock_guard lock(mutex);
            tasks.emplace_back(std::move(task));
        }
        cv.notify_one();
        return result;
    }

    bool dailyBackup(bool skipEmpty = false) {
        using namespace std::chrono;
        if (fs::exists(backup)) {
            // Filesystem clocks need not use the system clock epoch.
            auto age = fs::file_time_type::clock::now() - fs::last_write_time(backup);
            auto now = system_clock::now();
            if (floor<days>(now - age) == floor<days>(now)) {
                nextBackup = floor<days>(now) + days(1);
                return false;
            }
        }
        auto rows = records(*store);
        if (skipEmpty && rows.empty()) return false;
        ImportExport::saveDatabase(backup, rows);
        nextBackup = floor<days>(system_clock::now()) + days(1);
        return true;
    }

    template <class Fn> std::future<void> mutate(Fn fn) {
        return enqueue([this, fn = std::move(fn)](Store& db) mutable {
            Transaction tx;
            fn(db, tx);
            try {
                db.commit(tx);
            } catch (...) {
                store.reset();
                checkpointSize = 0;
                throw;
            }
            maintain();
        });
    }

    void maintain() {
        // Maintenance failures must never invite a retry of a committed write.
        using namespace std::chrono;
        auto now = system_clock::now();
        if (automatic && now >= nextBackup) {
            try {
                dailyBackup(true);
            } catch (...) {
                // Explicit backupDaily() still reports errors immediately.
                nextBackup = now + minutes(5);
            }
        }
        std::error_code ec;
        auto size = fs::file_size(wal, ec);
        if (ec || size < checkpointSize + checkpointInterval) return;
        try {
            store->checkpoint();
            checkpointSize = fs::file_size(wal, ec);
            if (ec) checkpointSize = size;
        } catch (...) {
            // Nuski requires reopening after an ambiguous durability failure.
            store.reset();
            checkpointSize = size;
        }
    }

    void run() {
        std::unique_ptr<nuski::core::FileLock> lock;
        try {
            if (dir.empty()) dir = nuski::core::StandardPaths::configDir() / "FractureGet";
            fs::create_directories(dir);
            lock = std::make_unique<nuski::core::FileLock>(dir / "catalog.lock");
            if (!lock->tryLock()) throw std::runtime_error("Catalog already in use");
            backup = dir / "daily.fgdb";
            wal = dir / "catalog.wal";
            store = openStore(wal, backup);
        } catch (...) {
            failure = std::current_exception();
        }
        std::unique_lock guard(mutex);
        for (;;) {
            cv.wait(guard, [this] { return stopping || !tasks.empty(); });
            if (tasks.empty()) break;
            auto task = std::move(tasks.front());
            tasks.pop_front();
            guard.unlock();
            task();
            guard.lock();
        }
        guard.unlock();
        store.reset();
    }
};

CatalogStore::CatalogStore(fs::path dir, bool daily)
    : worker_(std::make_unique<Worker>(std::move(dir), daily)) {}
CatalogStore::~CatalogStore() = default;
std::future<void> CatalogStore::put(Catalog rows) {
    return worker_->mutate([rows = std::move(rows)](Store&, Transaction& tx) mutable {
        ImportExport::prepareRows(rows);
        addPreparedRows(tx, rows);
    });
}
std::future<void> CatalogStore::erase(std::string key) {
    return worker_->mutate([key = std::move(key)](Store&, Transaction& tx) {
        checkKey(key);
        tx.erase(key);
    });
}
std::future<Catalog> CatalogStore::snapshot() { return worker_->enqueue(records); }
std::future<void> CatalogStore::beginFinalize(FinalizeIntent intent) {
    return worker_->mutate([intent = std::move(intent)](Store& store, Transaction& tx) {
        auto key = intentKey(intent.jobId);
        if (intent.stagingPath.empty() || intent.finalPath.empty() ||
            intent.stagingPath == intent.finalPath || store.snapshot().get(key))
            throw std::invalid_argument("Invalid or pending finalization");
        tx.putJson(key, Catalog{{"staging", intent.stagingPath}, {"final", intent.finalPath}});
    });
}
std::future<std::vector<FinalizeIntent>> CatalogStore::pendingFinalizations() {
    return worker_->enqueue([](Store& store) {
        std::vector<FinalizeIntent> pending;
        for (auto& [key, value] : store.snapshot().jsonPrefix(journal)) {
            auto doc = value.getIf<Catalog>();
            if (!doc) throw std::runtime_error("Invalid intent");
            pending.push_back(
                {key.substr(journal.size()), field(*doc, "staging"), field(*doc, "final")});
        }
        return pending;
    });
}
std::future<void> CatalogStore::finishFinalize(std::string id, JsonValue job) {
    return worker_->mutate(
        [id = std::move(id), job = std::move(job)](Store& store, Transaction& tx) {
            auto key = intentKey(id);
            if (!store.snapshot().get(key)) throw std::logic_error("Missing finalization intent");
            Catalog rows{{"jobs/" + id, job}};
            ImportExport::prepareRows(rows);
            addPreparedRows(tx, rows);
            tx.erase(key);
        });
}
std::future<void> CatalogStore::save(fs::path path) {
    return worker_->enqueue([path = std::move(path)](Store& store) {
        if (path.extension() != ".fgdb") throw std::invalid_argument("Expected .fgdb");
        ImportExport::saveDatabase(path, records(store));
    });
}
std::future<void> CatalogStore::open(fs::path path) {
    return worker_->mutate([path = std::move(path)](Store& store, Transaction& tx) {
        if (!store.snapshot().prefix(journal).empty())
            throw std::logic_error("Pending finalization");
        for (auto& row : store.snapshot().prefix(""))
            if (row.key != marker) tx.erase(row.key);
        addPreparedRows(tx, ImportExport::openDatabase(path));
    });
}
std::future<void> CatalogStore::merge(fs::path path) {
    return worker_->mutate([path = std::move(path)](Store& store, Transaction& tx) {
        auto rows = ImportExport::openDatabase(path);
        auto snapshot = store.snapshot();
        std::erase_if(rows, [&](const auto& row) { return snapshot.get(row.first).has_value(); });
        addPreparedRows(tx, rows);
    });
}
std::future<void> CatalogStore::setDailyBackup(bool enabled) {
    return worker_->enqueue(
        [worker = worker_.get(), enabled](Store&) { worker->automatic = enabled; });
}
std::future<bool> CatalogStore::backupDaily() {
    return worker_->enqueue([worker = worker_.get()](Store&) { return worker->dailyBackup(); });
}
} // namespace fractureget
