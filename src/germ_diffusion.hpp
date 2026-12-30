#pragma once

#include "germ_merge.hpp"

#include <span>
#include <stdexcept>

namespace oni_flux {

// Coordinates in a padded grid. Each anchor owns the right and upper edges.
struct GermRegion {
    unsigned width, x0, y0, x1, y1;
};

struct GermTile {
    float scale; // Effective game coefficient after snapshot eligibility checks.
    std::uint8_t state;
};

inline void validate_diffusion(std::span<const GermCount> grid, std::span<const GermTile> tiles,
                               GermRegion r, std::uint8_t id) {
    if (!r.width || grid.empty() || grid.size() != tiles.size() || grid.size() > UINT32_MAX ||
        grid.size() % r.width || r.x0 > r.x1 || r.y0 > r.y1 || r.x1 >= r.width ||
        r.y1 >= grid.size() / r.width || id == 255)
        throw std::invalid_argument("invalid padded diffusion region");
    for (std::size_t i = 0; i < grid.size(); ++i) {
        const auto c = grid[i];
        if (c.count < 0 || c.count > (1 << 24) || c.id != (c.count ? id : 255) ||
            !(tiles[i].scale >= 0 && tiles[i].scale <= 1))
            throw std::invalid_argument("unsupported diffusion snapshot");
    }
}

namespace detail {
#ifdef __CUDACC__
__host__ __device__
#endif
inline int counter_flux(const GermCount* grid, const GermTile* tiles, unsigned i, unsigned j) {
    if ((tiles[i].state & 3) != (tiles[j].state & 3)) return 0;
    const int difference = grid[j].count - grid[i].count;
    const float scale = tiles[difference > 0 ? j : i].scale;
    return static_cast<int>((static_cast<float>(difference) * 0.125f) * scale);
}
} // namespace detail

// Gather only edges owned by the rectangle, including its two outgoing halos.
// All participants read the same immutable input. Output must be disjoint.
#ifdef __CUDACC__
__host__ __device__
#endif
inline GermCount diffuse_counter(const GermCount* grid, const GermTile* tiles, GermRegion r,
                                 unsigned i, std::uint8_t id) {
    const unsigned x = i % r.width, y = i / r.width;
    const bool row = r.y0 <= y && y < r.y1;
    const bool column = r.x0 <= x && x < r.x1;
    int count = grid[i].count;
    if (row && r.x0 < x && x <= r.x1)
        count += detail::counter_flux(grid, tiles, i, i - 1);
    if (column && r.y0 < y && y <= r.y1)
        count += detail::counter_flux(grid, tiles, i, i - r.width);
    if (row && column) {
        count += detail::counter_flux(grid, tiles, i, i + 1);
        count += detail::counter_flux(grid, tiles, i, i + r.width);
    }
    return {count, static_cast<std::uint8_t>(count ? id : 255)};
}

inline void validate_mixed(std::span<const GermCount> grid, std::span<const GermTile> tiles,
                           GermRegion r, std::span<const float> weights) {
    if (!r.width || grid.empty() || grid.size() != tiles.size() || grid.size() > UINT32_MAX ||
        grid.size() % r.width || r.x0 > r.x1 || r.y0 > r.y1 || r.x1 >= r.width ||
        r.y1 >= grid.size() / r.width || weights.empty() || weights.size() > 255)
        throw std::invalid_argument("invalid mixed diffusion region or table");
    for (float w : weights)
        if (!(w > 0 && w <= FLT_MAX / 0x1p24f))
            throw std::invalid_argument("invalid game counter weight");
    for (std::size_t i = 0; i < grid.size(); ++i) {
        const auto c = grid[i];
        if (c.count < 0 || c.count > (1 << 24) ||
            (c.count ? c.id >= weights.size() : c.id != 255) ||
            !(tiles[i].scale >= 0 && tiles[i].scale <= 1))
            throw std::invalid_argument("invalid mixed diffusion cell");
    }
}

namespace detail {
// An edge is always oriented from its anchor to its right or upper neighbour.
// Ties between different types go to the second endpoint, even on a gather.
#ifdef __CUDACC__
__host__ __device__
#endif
inline bool gather_edge(GermCount& live, const GermCount* grid, const GermTile* tiles,
                        const float* weights, unsigned types, unsigned i, unsigned j) {
    if ((tiles[i].state & 3) != (tiles[j].state & 3)) return true;
    const auto a = grid[i], b = grid[j];
    int delta;
    if (a.id == b.id || a.id == 255 || b.id == 255) {
        delta = counter_flux(grid, tiles, i, j);
    } else {
        const float own = static_cast<float>(a.count) * weights[a.id];
        const float other = static_cast<float>(b.count) * weights[b.id];
        const bool give = own > other || (own == other && i > j);
        const unsigned source = give ? i : j;
        const auto amount = static_cast<int>(static_cast<float>(grid[source].count)
                                             * tiles[source].scale * 0.125f);
        delta = give ? -amount : amount;
    }
    if (!delta) return true;
    if (delta < 0) {
        // A previous collision can replace the snapshot type. A signed
        // cross-type debit is outside the nonnegative merge contract.
        if (live.id != a.id) return false;
        live.count += delta;
    } else if (!merge_germs(live, {delta, b.id}, weights, types)) {
        return false;
    }
    if (live.count <= 0) live = {0, 255};
    return true;
}
} // namespace detail

// Return the first unsupported direction (1 below, 2 left, 3 right, 4 above).
// Publish the output grid only if every destination succeeds.
#ifdef __CUDACC__
__host__ __device__
#endif
inline unsigned diffuse_mixed(const GermCount* grid, const GermTile* tiles, GermRegion r,
                              const float* weights, unsigned types, unsigned i, GermCount& output) {
    const unsigned x = i % r.width, y = i / r.width;
    const bool row = r.y0 <= y && y < r.y1;
    const bool column = r.x0 <= x && x < r.x1;
    auto live = grid[i];
    if (column && r.y0 < y && y <= r.y1 &&
        !detail::gather_edge(live, grid, tiles, weights, types, i, i - r.width)) return 1;
    if (row && r.x0 < x && x <= r.x1 &&
        !detail::gather_edge(live, grid, tiles, weights, types, i, i - 1)) return 2;
    if (column && row) {
        if (!detail::gather_edge(live, grid, tiles, weights, types, i, i + 1)) return 3;
        if (!detail::gather_edge(live, grid, tiles, weights, types, i, i + r.width)) return 4;
    }
    output = live;
    return 0;
}

} // namespace oni_flux
