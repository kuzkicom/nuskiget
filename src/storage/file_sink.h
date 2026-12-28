// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <nuski/core/fs.h>
#include <cstdint>
#include <span>
#include <string_view>

namespace fractureget {
// Owns a regular file. I/O failures throw std::system_error. Serialize resize,
// rename and metadata changes with all other operations on the same file.
class FileSink {
  public:
    enum class Open { Create, Resume, OpenOrCreate };
    explicit FileSink(std::filesystem::path path, Open mode = Open::Create);
    ~FileSink();
    FileSink(const FileSink&) = delete;
    FileSink& operator=(const FileSink&) = delete;
    const std::filesystem::path& path() const { return path_; }
    std::uint64_t size() const;
    void resize(std::uint64_t length, bool preallocate = false);
    // Returns the actual count for a single successful write, including short writes.
    size_t writeSome(std::uint64_t offset, std::string_view bytes);
    void write(std::uint64_t offset, std::string_view bytes);
    size_t read(std::uint64_t offset, std::span<char> bytes) const;
    void sync() const;
    void setServerMtime(std::int64_t epochSeconds);
    void renameTo(const std::filesystem::path& destination, bool replace = false);

  private:
    friend void markDownloaded(FileSink&, std::string_view);
    std::filesystem::path path_;
    nuski::core::NativeFileHandle handle_;
};

inline void FileSink::write(std::uint64_t offset, std::string_view bytes) {
    while (!bytes.empty()) {
        auto count = writeSome(offset, bytes);
        bytes.remove_prefix(count);
        offset += count;
    }
}
} // namespace fractureget
