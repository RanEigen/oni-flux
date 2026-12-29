#pragma once

#include "ordered_conduction.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>
#include <stdexcept>

namespace oni_flux {

// Host-side material data. Surface factors are indexed by the opposite phase
// (gas, liquid, solid). Phase zero has no material-specific multiplier.
struct ContactMaterial {
    float conductivity;
    std::array<float, 3> surface;
    std::uint8_t phase;
    std::uint8_t insulation;
};

namespace detail {
inline float contact_factor(const ContactMaterial& a, const ContactMaterial& b) {
    if (a.conductivity == 0 || b.conductivity == 0) return 0;
    const auto scale = [](const ContactMaterial& m) {
        const float byte = m.insulation;
        return (byte * byte * (1.f / 65025.f)) * m.conductivity;
    };
    const float base = a.insulation == 255 && b.insulation == 255
        ? std::exp((std::log(a.conductivity) + std::log(b.conductivity)) * 0.5f)
        : std::min(scale(a), scale(b));
    const float left = b.phase ? a.surface[b.phase - 1] : 1.f;
    const float right = a.phase ? b.surface[a.phase - 1] : 1.f;
    const float result = base * (left * right);
    if (!std::isfinite(result)) throw std::overflow_error("contact coefficient overflow");
    return result;
}
} // namespace detail

// Rebuild whenever the material, phase or insulation changes. CPU and GPU
// consume the same rounded edge values, including the host log/exp result.
inline void prepare_contacts(std::size_t width, std::span<ConductionCell> cells,
                             std::span<const ContactMaterial> materials) {
    if (!width || cells.empty() || cells.size() % width || cells.size() != materials.size())
        throw std::invalid_argument("invalid contact grid dimensions");
    const auto valid = [](float x) { return std::isfinite(x) && x >= 0; };
    for (const auto& m : materials) {
        if (m.phase > 3 || !valid(m.conductivity) ||
            !std::all_of(m.surface.begin(), m.surface.end(), valid))
            throw std::invalid_argument("invalid contact material");
    }
    for (std::size_t i = 0; i < cells.size(); ++i) {
        const auto edge = [&](std::size_t j) {
            if (cells[i].capacity == 0 || cells[j].capacity == 0) return 0.f;
            return detail::contact_factor(materials[i], materials[j]);
        };
        cells[i].right = i % width + 1 < width ? edge(i + 1) : 0.f;
        cells[i].above = i < cells.size() - width ? edge(i + width) : 0.f;
    }
}

} // namespace oni_flux
