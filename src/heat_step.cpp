#include "heat_step.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace oni_flux {

std::vector<double> heat_step(std::size_t width, std::span<const double> temperature,
                              std::span<const double> capacity, double conductance, double seconds,
                              std::span<const double> conductivity) {
    const auto size = temperature.size();
    if (width == 0 || size == 0 || size % width != 0 || capacity.size() != size ||
        (!conductivity.empty() && conductivity.size() != size)) {
        throw std::invalid_argument("invalid heat grid dimensions");
    }
    const auto nonnegative = [](double x) { return std::isfinite(x) && x >= 0; };
    if (!nonnegative(conductance) || !nonnegative(seconds)) {
        throw std::invalid_argument("invalid heat step parameters");
    }
    const double coupling = conductance * seconds;
    if (!std::isfinite(coupling)) {
        throw std::invalid_argument("heat coupling overflow");
    }
    for (std::size_t i = 0; i < size; ++i) {
        if (!conductivity.empty() && !nonnegative(conductivity[i])) {
            throw std::invalid_argument("invalid conductivity");
        }
        if (!nonnegative(temperature[i]) || !nonnegative(capacity[i])) {
            throw std::invalid_argument("invalid temperature or heat capacity");
        }
    }

    std::vector<double> next(temperature.begin(), temperature.end());
    if (coupling == 0) {
        return next;
    }
    for (std::size_t i = 0; i < size; ++i) {
        if (capacity[i] == 0) {
            continue;
        }
        // Gather from the old buffer only. Each cell owns exactly one output.
        std::size_t neighbors[4];
        std::size_t count = 0;
        const auto add = [&](std::size_t j) {
            if (capacity[j] > 0 && (conductivity.empty() || (conductivity[i] > 0 && conductivity[j] > 0))) {
                neighbors[count++] = j;
            }
        };
        if (i % width != 0) add(i - 1);
        if (i % width != width - 1) add(i + 1);
        if (i >= width) add(i - width);
        if (i < size - width) add(i + width);
        if (count == 0) {
            continue;
        }
        double total = 0;
        double delta = 0;
        for (std::size_t k = 0; k < count; ++k) {
            const auto j = neighbors[k];
            double face = coupling;
            if (!conductivity.empty()) {
                const auto lo = std::min(conductivity[i], conductivity[j]);
                const auto hi = std::max(conductivity[i], conductivity[j]);
                face *= lo / (0.5 + 0.5 * (lo / hi));
            }
            total += face;
            if (total > capacity[i]) {
                throw std::invalid_argument("heat step exceeds explicit stability bound");
            }
            delta += (face / capacity[i]) * (temperature[j] - temperature[i]);
        }
        next[i] = temperature[i] + delta;
        if (!nonnegative(next[i])) {
            throw std::overflow_error("invalid heat step result");
        }
    }
    return next;
}

} // namespace oni_flux
