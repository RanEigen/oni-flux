#pragma once

#include <cstdint>

namespace oni_flux {

// A read-only decision before product splitting, displacement and events.
// Only occupied cells receive a rule. 0xffff denotes an absent target.
struct TransitionRule {
    float low, high;
    std::uint16_t lower, higher;
    bool occupied;
    bool local_only = false; // Explicitly verified for both enabled directions.
};

enum class Transition { none, heating, cooling };

struct TransitionChoice {
    Transition branch = Transition::none;
    std::uint16_t target = 0xffff;
    bool operator==(const TransitionChoice&) const = default;
};

struct TransitionHit {
    std::uint32_t cell;
    TransitionChoice choice;
};

// Temperatures and active thresholds have been checked for finiteness.
// Compare the two backends' choices exactly, even in temperature tolerance mode.
#if defined(__CUDACC__)
__host__ __device__
#endif
inline TransitionChoice transition_choice(const TransitionRule& rule, float temperature,
                                           std::uint32_t element_count) {
    if (!rule.occupied) return {};
    if (rule.higher != 0xffff && temperature > rule.high + 3.f) {
        if (rule.higher >= element_count) return {};
        return {Transition::heating, rule.higher};
    }
    if (rule.lower < element_count && rule.lower != 0xffff && temperature < rule.low - 3.f)
        return {Transition::cooling, rule.lower};
    return {};
}

} // namespace oni_flux
