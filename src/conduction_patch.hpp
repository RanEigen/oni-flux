#pragma once

#include "ordered_conduction.hpp"

#include <bit>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>

namespace oni_flux {

struct ConductionPatch {
    std::size_t index;
    ConductionCell value;
};

// Compare the candidate's own download before and after the host phase pass.
// This includes contacts stored outside the region without copying CPU reference
// temperatures into the device trajectory.
inline std::vector<ConductionPatch> conduction_patches(std::span<const ConductionCell> before,
                                                       std::span<const ConductionCell> after) {
    if (before.size() != after.size()) throw std::invalid_argument("patch grid size mismatch");
    const auto bits = [](float x) { return std::bit_cast<std::uint32_t>(x); };
    std::vector<ConductionPatch> result;
    for (std::size_t i = 0; i < before.size(); ++i) {
        const auto& a = before[i];
        const auto& b = after[i];
        if (bits(a.temperature) != bits(b.temperature) || bits(a.capacity) != bits(b.capacity) ||
            bits(a.right) != bits(b.right) || bits(a.above) != bits(b.above))
            result.push_back({i, b});
    }
    return result;
}

inline void validate_patches(std::span<const ConductionPatch> patches, std::size_t size) {
    for (std::size_t i = 0; i < patches.size(); ++i) {
        if (patches[i].index >= size || (i && patches[i - 1].index >= patches[i].index))
            throw std::invalid_argument("patch indices must be unique, increasing and in range");
    }
}

} // namespace oni_flux
