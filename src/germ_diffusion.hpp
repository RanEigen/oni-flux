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

} // namespace oni_flux
