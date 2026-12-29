// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
// Phase 0 Spike S2: Measure Nuski::store commit latency with 1k/10k catalog rows
// vs alternating A/B 4 KiB sidecar slot sync.

#include <nuski/core/fs.h>
#include <nuski/core/json.h>
#include <nuski/store/store.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

#ifdef _WIN32
#include <io.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace {

double elapsedMs(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

double benchSidecarAb(const std::filesystem::path& path, int iterations) {
    std::array<char, 4096> slot{};
    slot[0] = 'N';
    slot[1] = 'G';
    slot[2] = 'M';
    slot[3] = '1';
    const auto t0 = std::chrono::steady_clock::now();
#ifdef _WIN32
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return -1.0;
    for (int i = 0; i < iterations; ++i) {
        OVERLAPPED ov{};
        ov.Offset = static_cast<DWORD>((i % 2) * 4096);
        DWORD written = 0;
        WriteFile(h, slot.data(), static_cast<DWORD>(slot.size()), &written, &ov);
        FlushFileBuffers(h);
    }
    CloseHandle(h);
#else
    int fd = ::open(path.c_str(), O_RDWR | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1.0;
    for (int i = 0; i < iterations; ++i) {
        (void)::pwrite(fd, slot.data(), slot.size(), static_cast<off_t>((i % 2) * 4096));
#ifdef __APPLE__
        (void)::fcntl(fd, F_BARRIERFSYNC);
#else
        (void)::fdatasync(fd);
#endif
    }
    ::close(fd);
#endif
    return elapsedMs(t0) / static_cast<double>(iterations);
}

} // namespace

int main() {
    const auto dir = std::filesystem::temp_directory_path() /
                     ("ng_spike_s2_" + nuski::core::uuidV4());
    std::filesystem::create_directories(dir);
    struct Guard {
        std::filesystem::path p;
        ~Guard() {
            std::error_code ec;
            std::filesystem::remove_all(p, ec);
        }
    } guard{dir};

    nuski::store::Store store(dir / "catalog.wal");

    // Seed 2000 realistic job catalog rows in one transaction
    {
        nuski::store::Transaction tx;
        for (int i = 0; i < 2000; ++i) {
            nuski::core::JsonValue obj = nuski::core::JsonValue::Object{
                {"id", "job-" + std::to_string(i)},
                {"url", "https://mirror.example.org/releases/archive-" + std::to_string(i) + ".iso"},
                {"status", "Completed"},
                {"size", std::int64_t{4294967296LL}},
            };
            tx.putJson("job/" + std::to_string(i), obj);
        }
        const auto t0 = std::chrono::steady_clock::now();
        store.commit(tx);
        std::cout << "[S2] Seed 2000 rows commit: " << elapsedMs(t0) << " ms\n";
    }

    // Measure 20 single-row updates against 2000-row COW map
    const auto t1 = std::chrono::steady_clock::now();
    for (int i = 0; i < 20; ++i) {
        nuski::store::Transaction tx;
        tx.put("job/0/state", "Running-" + std::to_string(i));
        store.commit(tx);
    }
    const double storeAvgMs = elapsedMs(t1) / 20.0;
    const double sidecarAvgMs = benchSidecarAb(dir / "sample.jc!.ngm", 20);

    std::cout << "[S2] Nuski::store single-row commit avg (2k rows): " << storeAvgMs << " ms\n";
    std::cout << "[S2] A/B 4 KiB sidecar slot sync avg: " << sidecarAvgMs << " ms\n";
    return (sidecarAvgMs >= 0.0) ? 0 : 1;
}
