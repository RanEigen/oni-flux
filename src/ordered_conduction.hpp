#pragma once

#include <cstddef>

namespace oni_flux {

// Independent gather for the conduction stage described in docs/ordered-conduction.md.
// One dense rectangular region, increasing y upwards. Each edge is stored once.
// Inputs must be finite and nonnegative. A zero capacity denotes an inactive cell.
struct ConductionCell {
    float temperature;
    float capacity;
    float right;
    float above;
};

// Nonnegative source and sink totals. Each writer needs its own ledger.
struct ClampEnergy {
    double added = 0;
    double removed = 0;
};

namespace detail {

#if defined(__CUDACC__)
__host__ __device__
#endif
inline float apply_contact(const ConductionCell& self, const ConductionCell& other,
                           float conductance, float live, ClampEnergy* ledger) {
    const float gap = other.temperature - self.temperature;
    if (other.capacity == 0 || (gap > -1.0f && gap < 1.0f)) return live;

    if (conductance > 0) {
        const bool warming = gap > 0;
        const double own = self.temperature, neighbor = other.temperature;
        const double c = self.capacity, n = other.capacity;
        const double equilibrium = (own * c + neighbor * n) / (c + n);
        const double distance = warming ? neighbor - own : own - neighbor;
        const double smaller = c < n ? c : n;
        const double bound = (distance * 0.25) * smaller;
        const double requested = distance * conductance * static_cast<double>(0.2f);
        const double transferred = requested < bound ? requested : bound;
        // Preserve the different rounding paths on the hot and cold sides.
        double target = warming ? own + transferred / c : own + (-1.0 / c) * transferred;
        if (warming ? target > equilibrium : target < equilibrium) target = equilibrium;
        live += static_cast<float>(target) - self.temperature;
    }
    const float bounded = live < 1 ? 1 : (live > 10000 ? 10000 : live);
    if (ledger && bounded != live) {
        const double change = (static_cast<double>(bounded) - live) * self.capacity;
        if (change > 0) ledger->added += change;
        else ledger->removed -= change;
    }
    return bounded;
}

} // namespace detail

// Half-open coordinates in the unpadded grid. An empty rectangle is a no-op.
struct ConductionRegion {
    std::size_t x0, y0, x1, y1;

    bool valid(std::size_t width, std::size_t height) const {
        return x0 <= x1 && y0 <= y1 && x1 <= width && y1 <= height;
    }
};

// Precondition: i < size, width > 0, size % width == 0. Never write into cells
// during a pass. Each worker owns one output and reads the same old snapshot.
#if defined(__CUDACC__)
__host__ __device__
#endif
inline float ordered_conduction_cell(const ConductionCell* cells, std::size_t i,
                                     std::size_t width, ConductionRegion region,
                                     ClampEnergy* ledger = nullptr) {
    const auto x = i % width, y = i / width;
    const auto& self = cells[i];
    float result = self.temperature;
    if (self.capacity == 0 || x < region.x0 || x >= region.x1 || y < region.y0 || y >= region.y1)
        return result;

    // Incoming contacts from the previous row and column precede outgoing ones.
    if (y > region.y0)
        result = detail::apply_contact(self, cells[i - width], cells[i - width].above, result, ledger);
    if (x > region.x0)
        result = detail::apply_contact(self, cells[i - 1], cells[i - 1].right, result, ledger);
    if (x + 1 < region.x1)
        result = detail::apply_contact(self, cells[i + 1], self.right, result, ledger);
    if (y + 1 < region.y1)
        result = detail::apply_contact(self, cells[i + width], self.above, result, ledger);
    return result;
}

#if defined(__CUDACC__)
__host__ __device__
#endif
inline float ordered_conduction_cell(const ConductionCell* cells, std::size_t i,
                                     std::size_t width, std::size_t size) {
    return ordered_conduction_cell(cells, i, width, {0, 0, width, size / width});
}

} // namespace oni_flux
