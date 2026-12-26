#pragma once

#include "ordered_conduction.hpp"
#include "transition_probe.hpp"

#include <bit>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>

namespace oni_flux {

struct ResidentMaterial {
    float mass;
    std::uint16_t element;
};

// Only for unique, host-approved hits with no products, drops or notifications.
#if defined(__CUDACC__)
__host__ __device__
#endif
inline void apply_local_hit(ConductionCell* cells, ResidentMaterial* materials,
                            const float* specific_heat, TransitionHit hit) {
    auto& cell = cells[hit.cell];
    auto& material = materials[hit.cell];
    material.element = hit.choice.target;
    cell.temperature += hit.choice.branch == Transition::heating ? -1.5f : 1.5f;
    cell.capacity = material.mass * specific_heat[material.element];
}

struct ConductionPatch {
    std::size_t index;
    float right, above;
    TransitionRule rule;
};

// Compare the candidate's own download before and after the host phase pass.
// This includes contacts stored outside the region without copying CPU reference
// temperatures into the device trajectory.
inline std::vector<ConductionPatch> conduction_patches(
    std::span<const ConductionCell> before, std::span<const ConductionCell> after,
    std::span<const TransitionRule> previous, std::span<const TransitionRule> updated) {
    if (before.size() != after.size() || before.size() != previous.size() || before.size() != updated.size())
        throw std::invalid_argument("patch grid size mismatch");
    const auto bits = [](float x) { return std::bit_cast<std::uint32_t>(x); };
    std::vector<ConductionPatch> result;
    for (std::size_t i = 0; i < before.size(); ++i) {
        const auto& a = before[i];
        const auto& b = after[i];
        const auto& old = previous[i];
        const auto& rule = updated[i];
        if (bits(a.temperature) != bits(b.temperature) || bits(a.capacity) != bits(b.capacity) ||
            bits(a.right) != bits(b.right) || bits(a.above) != bits(b.above) ||
            old.occupied != rule.occupied || old.lower != rule.lower || old.higher != rule.higher ||
            bits(old.low) != bits(rule.low) || bits(old.high) != bits(rule.high))
            result.push_back({i, b.right, b.above, rule});
    }
    return result;
}

// One writer per validated index. The next scan must see both fields together.
#if defined(__CUDACC__)
__host__ __device__
#endif
inline void apply_conduction_patch(ConductionCell* current, TransitionRule* rules,
                                   const ConductionPatch& patch) {
    current[patch.index].right = patch.right;
    current[patch.index].above = patch.above;
    if (rules) rules[patch.index] = patch.rule;
}

inline void validate_patches(std::span<const ConductionPatch> patches, std::size_t size) {
    for (std::size_t i = 0; i < patches.size(); ++i) {
        if (patches[i].index >= size || (i && patches[i - 1].index >= patches[i].index))
            throw std::invalid_argument("patch indices must be unique, increasing and in range");
    }
}

} // namespace oni_flux
