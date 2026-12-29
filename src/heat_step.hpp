#pragma once

#include <cstddef>
#include <span>
#include <vector>

namespace oni_flux {

// Row-major closed grid. Capacity is mass times specific heat (J/K).
// Zero capacity denotes insulated vacuum. Conductance (W/K) is uniform
// across occupied faces unless scaled by the harmonic mean of the two
// optional dimensionless conductivity factors. Zero blocks heat transfer.
[[nodiscard]] std::vector<double> heat_step(
    std::size_t width, std::span<const double> temperature,
    std::span<const double> capacity, double conductance, double seconds,
    std::span<const double> conductivity = {});

} // namespace oni_flux
