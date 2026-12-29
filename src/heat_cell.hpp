#pragma once

#include <cstddef>

namespace oni_flux::detail {

// Precondition: rectangular grid, finite nonnegative data and stable coupling.
// The launch site checks the index. No writes to either source array.
#if defined(__CUDACC__)
__host__ __device__
#endif
inline double heat_cell(std::size_t i, std::size_t width, std::size_t size,
                        const double* t, const double* capacity, double coupling,
                        const double* conductivity = nullptr) {
    if (capacity[i] == 0 || coupling == 0) return t[i];
    if (conductivity && conductivity[i] == 0) return t[i];
    bool connected = false;
    const auto exchange = [=, &connected](std::size_t j) {
        if (capacity[j] == 0 || (conductivity && conductivity[j] == 0)) return 0.0;
        connected = true;
        double face = coupling;
        if (conductivity) {
            const double a = conductivity[i], b = conductivity[j];
            const double low = a < b ? a : b;
            const double high = a < b ? b : a;
            face *= low / (0.5 + 0.5 * (low / high));
        }
        return (face / capacity[i]) * (t[j] - t[i]);
    };
    const auto x = i % width;
    double delta = 0;
    if (x > 0) delta += exchange(i - 1);
    if (x + 1 < width) delta += exchange(i + 1);
    if (i >= width) delta += exchange(i - width);
    if (i < size - width) delta += exchange(i + width);
    return connected ? t[i] + delta : t[i];
}

} // namespace oni_flux::detail
