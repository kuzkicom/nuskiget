// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "jet_block_map.h"
#include <cmath>
#include <nuski/ui/ui_context.h>
namespace fractureget {
using namespace nuski;
JetBlockMapWidget::JetBlockMapWidget() : Widget(ui::SemanticRole::Image, "Transfer block map") {
    semanticId = "transfer.map";
    preferred.height = 72;
    tooltip = legend;
}
void JetBlockMapWidget::update(std::uint64_t total, std::span<const Extent> spans,
                               std::uint64_t block) {
    size_ = total == kUnknownSize ? 0 : total;
    block_ = std::max<std::uint64_t>(1, block);
    spans_.assign(spans.begin(), spans.end());
    std::size_t active = 0, stopping = 0;
    for (const auto &e : spans_) {
        active += e.state == ExtentState::Leased;
        stopping += e.state == ExtentState::Revoking;
    }
    tooltip = std::string(legend) + ". " + std::to_string(active) + " active, " +
              std::to_string(stopping) + " stopping";
    if (!size_)
        tooltip += ". No known byte range";
    requestFrame();
}
std::vector<ExtentState> JetBlockMapWidget::buckets(std::size_t limit) const {
    if (!size_ || !limit)
        return {};
    const auto n = static_cast<std::size_t>(
        std::min<std::uint64_t>(std::min<std::size_t>(4096, limit), 1 + (size_ - 1) / block_));
    // Range differences preserve tiny active spans even in a mixed bucket.
    std::vector<std::array<int, 4>> changes(n + 1);
    auto add = [&](std::uint64_t a, std::uint64_t b, ExtentState state) {
        b = std::min(b, size_);
        if (a >= b)
            return;
        auto index = [&](std::uint64_t pos) {
            return std::min(n - 1, static_cast<std::size_t>(static_cast<long double>(pos) *
                                                            static_cast<long double>(n) /
                                                            static_cast<long double>(size_)));
        };
        auto k = static_cast<unsigned>(state);
        if (k >= 4)
            return;
        ++changes[index(a)][k];
        --changes[index(b - 1) + 1][k];
    };
    for (const auto &e : spans_) {
        if (e.begin >= e.end)
            continue;
        auto middle = std::clamp(e.written, e.begin, e.end);
        add(e.begin, middle, ExtentState::Sealed);
        add(middle, e.end, e.state);
    }
    std::array<int, 4> count{};
    std::vector<ExtentState> out(n);
    for (std::size_t i = 0; i < n; ++i) {
        for (unsigned j = 0; j < 4; ++j)
            count[j] += changes[i][j];
        out[i] = count[2]   ? ExtentState::Revoking
                 : count[1] ? ExtentState::Leased
                 : count[0] ? ExtentState::Free
                 : count[3] ? ExtentState::Sealed
                            : ExtentState::Free;
    }
    return out;
}
void JetBlockMapWidget::paint(gfx::Painter &painter, ui::UiContext &c) {
    auto r = c.physical(bounds);
    if (r.empty() || !std::isfinite(r.width) || !std::isfinite(r.height))
        return;
    auto capacity = [](float v) {
        return static_cast<std::size_t>(std::clamp(v / 9, 1.f, 4096.f));
    };
    auto cols = capacity(r.width);
    auto cells = buckets(cols * capacity(r.height));
    if (cells.empty()) {
        c.text(painter, bounds, "Waiting for a byte range", c.theme.text, 13, true);
        return;
    }
    cols = std::min(cols, cells.size());
    float w = r.width / static_cast<float>(cols),
          h = r.height / static_cast<float>((cells.size() + cols - 1) / cols);
    canvas::Canvas2D pen(painter, c.glyphs.atlas, c.sprites.atlas, r, &cache_);
    const std::array colors{c.theme.text, c.theme.accent, c.theme.danger, c.theme.success};
    const auto s = std::min(w, h) * .39f;
    for (std::size_t k = 0; k < colors.size(); ++k) {
        auto state = static_cast<ExtentState>(k);
        pen.beginPath();
        bool used = false;
        for (std::size_t i = 0; i < cells.size(); ++i) {
            if (state != cells[i])
                continue;
            used = true;
            float x = r.x + (static_cast<float>(i % cols) + .5f) * w;
            float y = r.y + (static_cast<float>(i / cols) + .5f) * h;
            if (state == ExtentState::Free)
                pen.ellipse(x, y, s * .36f, s * .36f);
            else if (state == ExtentState::Sealed) {
                pen.roundedRect({x - s, y - s, 2 * s, 2 * s});
            } else {
                pen.roundedRect({x - s, y - .3f * s, 2 * s, .6f * s});
                if (state == ExtentState::Revoking) {
                    pen.roundedRect({x - .3f * s, y - s, .6f * s, 2 * s});
                }
            }
        }
        if (used)
            pen.fill(ui::UiContext::rgba(ensureContrast(colors[k], c.theme.surface, 3)));
    }
}
} // namespace fractureget
