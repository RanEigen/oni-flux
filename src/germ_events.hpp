#pragma once

#include "germ_merge.hpp"

#include <limits>
#include <numeric>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace oni_flux {

struct GermEvent {
    unsigned cell;
    GermCount value;
};

struct GermBatch {
    std::vector<unsigned> offsets;
    std::vector<GermCount> values;
    std::vector<unsigned> positions;
};

// One simulation step. Inputs must already contain the amounts to deliver:
// no event here may read a different cell's evolving state.
inline GermBatch group_germ_events(std::size_t cells, std::span<const GermEvent> events) {
    constexpr auto max_index = std::numeric_limits<unsigned>::max();
    if (!cells || cells > max_index || events.size() > max_index)
        throw std::length_error("invalid game counter batch size");
    GermBatch batch;
    batch.offsets.resize(cells + 1);
    for (std::size_t i = 0; i < events.size(); ++i) {
        const auto cell = events[i].cell;
        if (cell >= cells)
            throw std::out_of_range("invalid destination at event=" + std::to_string(i + 1));
        ++batch.offsets[cell + 1];
    }
    std::partial_sum(batch.offsets.begin(), batch.offsets.end(), batch.offsets.begin());
    auto cursor = batch.offsets;
    batch.values.resize(events.size());
    batch.positions.resize(events.size());
    for (std::size_t i = 0; i < events.size(); ++i) {
        const auto dest = cursor[events[i].cell]++;
        batch.values[dest] = events[i].value;
        batch.positions[dest] = static_cast<unsigned>(i + 1);
    }
    return batch;
}

// The caller retains the mapping on the host. A fault must belong to the
// reported cell before it can be translated back to the original stream.
inline unsigned original_event(const GermBatch& batch, std::size_t cell, unsigned fault) {
    if (!fault) return 0;
    if (fault <= batch.offsets.at(cell) || fault > batch.offsets.at(cell + 1))
        throw std::out_of_range("fault outside destination range");
    return batch.positions.at(fault - 1);
}

inline std::vector<unsigned> apply_germ_events(std::span<GermCount> grid,
                                              std::span<const GermEvent> events,
                                              std::span<const float> weights) {
    const auto batch = group_germ_events(grid.size(), events);
    std::vector<unsigned> faults(grid.size());
    for (std::size_t i = 0; i < grid.size(); ++i) {
        const auto fault = merge_germ_range(grid[i], batch.values.data(), batch.offsets[i],
                                            batch.offsets[i + 1], weights.data(), weights.size());
        faults[i] = original_event(batch, i, fault);
    }
    return faults;
}

} // namespace oni_flux
