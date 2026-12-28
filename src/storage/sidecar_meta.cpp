// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "sidecar_codec.h"
#include <nuski/store/store.h>
#include <algorithm>
#include <stdexcept>

namespace fractureget {
namespace {
// Little-endian FGM1. The last four bytes cover the whole preceding slot.
// Store 56 low bits per endpoint. Sorted high parts (0..127) fit in 640
// bits by setting bit (endpoint index + high part) for each endpoint.
// This leaves 400 bytes for validators even with all 256 fragments.
using sidecar_codec::Slot;
constexpr size_t crcPos = 4092, highPos = crcPos - 80, lowPos = highPos - 512 * 7, header = 26;
void put(Slot& b, size_t at, std::uint64_t n, size_t width) {
    for (size_t i = 0; i < width; ++i) {
        b[at + i] = static_cast<char>(n & 255);
        n >>= 8;
    }
}
std::uint64_t get(const Slot& b, size_t at, size_t width) {
    std::uint64_t n = 0;
    while (width)
        n = n * 256 + static_cast<unsigned char>(b[at + --width]);
    return n;
}
std::uint32_t checksum(const Slot& b) { return nuski::store::crc32c({b.data(), crcPos}); }
bool valid(const SidecarMeta& m, std::uint64_t size) {
    if (m.sealed.size() > kMaxFragmentsPerJob ||
        (m.totalBytes != kUnknownSize && m.totalBytes > INT64_MAX))
        return false;
    if (m.etag.size() > lowPos - header || m.lastModified.size() > lowPos - header - m.etag.size())
        return false;
    std::uint64_t prev = 0;
    for (auto [start, end] : m.sealed) {
        if (start < prev || start >= end || end > size || end > m.totalBytes) return false;
        prev = end;
    }
    return true;
}

} // namespace

namespace sidecar_codec {
Slot encode(const SidecarMeta& m, std::uint64_t seq) {
    if (!seq || !valid(m, INT64_MAX)) throw std::invalid_argument("Invalid slot");
    Slot b{};
    std::copy_n("FGM1", 4, b.data());
    put(b, 4, seq, 8);
    put(b, 12, m.totalBytes, 8);
    put(b, 20, m.sealed.size(), 2);
    put(b, 22, m.etag.size(), 2);
    put(b, 24, m.lastModified.size(), 2);
    auto next = std::copy(m.etag.begin(), m.etag.end(), b.data() + header);
    std::copy(m.lastModified.begin(), m.lastModified.end(), next);
    size_t i = 0;
    for (auto [start, end] : m.sealed) {
        for (auto point : {start, end}) {
            put(b, lowPos + 7 * i, point, 7);
            auto bit = i + static_cast<size_t>(point >> 56);
            b[highPos + bit / 8] |= static_cast<char>(1u << (bit % 8));
            ++i;
        }
    }
    put(b, crcPos, checksum(b), 4);
    return b;
}

std::optional<SidecarMeta> decode(const Slot& b, size_t slot, std::uint64_t size) {
    if (std::string_view(b.data(), 4) != "FGM1" || checksum(b) != get(b, crcPos, 4)) return {};
    SidecarMeta m;
    m.sequence = get(b, 4, 8);
    m.totalBytes = get(b, 12, 8);
    auto count = get(b, 20, 2), a = get(b, 22, 2), l = get(b, 24, 2);
    if (!m.sequence || m.sequence % 2 != slot || count > kMaxFragmentsPerJob ||
        header + a + l > lowPos)
        return {};
    m.etag.assign(b.data() + header, static_cast<size_t>(a));
    m.lastModified.assign(b.data() + header + a, static_cast<size_t>(l));
    size_t i = 0;
    for (size_t bit = 0; bit < 640; ++bit) {
        if (!(static_cast<unsigned char>(b[highPos + bit / 8]) & (1u << (bit % 8)))) continue;
        if (i >= count * 2 || bit - i > 127) return {};
        auto point = get(b, lowPos + 7 * i, 7) | (std::uint64_t(bit - i) << 56);
        if (i % 2)
            m.sealed.back().end = point;
        else
            m.sealed.push_back({point, 0});
        ++i;
    }
    if (i != count * 2 || !valid(m, size)) return {};
    return m;
}

} // namespace sidecar_codec

namespace {
std::optional<SidecarMeta> latest(const FileSink& meta, std::uint64_t size) {
    Slot b{};
    std::optional<SidecarMeta> best;
    for (size_t i = 0; i < 2; ++i) {
        if (meta.read(i * b.size(), b) != b.size()) continue;
        auto m = sidecar_codec::decode(b, i, size);
        if (m && (!best || m->sequence > best->sequence)) best = std::move(m);
    }
    return best;
}

std::filesystem::path sidecar(const FileSink& data) {
    auto path = data.path();
    path += ".fgm";
    return path;
}
} // namespace
std::optional<SidecarMeta> SidecarMeta::recover(const FileSink& data) {
    auto path = sidecar(data);
    if (!std::filesystem::exists(path)) return {};
    return latest(FileSink(path, FileSink::Open::Resume), data.size());
}

std::uint64_t SidecarMeta::checkpoint(FileSink& data) const {
    if (!valid(*this, data.size())) throw std::invalid_argument("Invalid checkpoint");
    data.sync();
    FileSink meta(sidecar(data), FileSink::Open::OpenOrCreate);
    auto last = latest(meta, INT64_MAX);
    auto seq = last ? last->sequence + 1 : 1;
    if (!seq) throw std::overflow_error("Checkpoint sequence exhausted");
    auto b = sidecar_codec::encode(*this, seq);
    meta.write(seq % 2 * b.size(), {b.data(), b.size()});
    meta.sync();
    if (!last && !nuski::core::fsyncDir(meta.path().parent_path()))
        throw std::runtime_error("Checkpoint directory sync failed");
    return seq;
}
} // namespace fractureget
