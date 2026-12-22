#pragma once

#include <cstddef>

namespace oni_flux::detail {

// Precondition: rectangular grid, finite nonnegative data and stable coupling.
// The launch site checks the index. No writes to either source array.
#if defined(__CUDACC__)
__host__ __device__
#endif
inline double heat_cell(std::size_t i, std::size_t width, std::size_t size,
                        const double* t, const double* capacity, double coupling) {
    if (capacity[i] == 0 || coupling == 0) return t[i];
    const auto x = i % width;
    double delta = 0;
    const bool left = x > 0 && capacity[i - 1] > 0;
    const bool right = x + 1 < width && capacity[i + 1] > 0;
    const bool up = i >= width && capacity[i - width] > 0;
    const bool down = i < size - width && capacity[i + width] > 0;
    if (!(left || right || up || down)) return t[i];
    const double weight = coupling / capacity[i];
    if (left)
        delta += weight * (t[i - 1] - t[i]);
    if (right)
        delta += weight * (t[i + 1] - t[i]);
    if (up)
        delta += weight * (t[i - width] - t[i]);
    if (down)
        delta += weight * (t[i + width] - t[i]);
    return t[i] + delta;
}

} // namespace oni_flux::detail
