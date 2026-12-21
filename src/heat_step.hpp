#pragma once

#include <cstddef>
#include <span>
#include <vector>

namespace oni_flux {

// Row-major closed grid. Capacity is mass times specific heat (J/K).
// Zero capacity denotes insulated vacuum. Conductance (W/K) is uniform
// across occupied faces. The returned grid never aliases either input.
[[nodiscard]] std::vector<double> heat_step(
    std::size_t width, std::span<const double> temperature,
    std::span<const double> capacity, double conductance, double seconds);

} // namespace oni_flux
