#pragma once

#include "conduction_patch.hpp"

#include <cfloat>
#include <string>

namespace oni_flux {

// Numeric ordering is (schedule slot, row-major cell, field). Slot zero is
// the initial grid. Empty rectangles retain their positions in the schedule.
using FaultKey = unsigned long long;
static_assert(sizeof(FaultKey) == 8);
inline constexpr FaultKey no_fault = ~0ULL;
inline constexpr std::size_t max_checked_slots = (1u << 29) - 1;

#if defined(__CUDACC__)
__host__ __device__
#endif
inline FaultKey batch_fault(std::size_t slot, std::size_t index,
                            const ConductionCell& cell, const ResidentMaterial& material) {
    const float values[] = {cell.temperature, cell.capacity, cell.right, cell.above, material.mass};
    for (unsigned field = 0; field < 5; ++field) {
        const float value = values[field];
        if (!(value >= 0.f && value <= FLT_MAX))
            return (static_cast<FaultKey>(slot) << 35) | (static_cast<FaultKey>(index) << 3) | field;
    }
    return no_fault;
}

struct BatchEvent {
    std::uint32_t slot, cell;
    TransitionChoice choice;
};

// One local decision per cell per slot. Absence means no transition.
inline void validate_events(std::span<const BatchEvent> events, std::span<const ConductionRegion> schedule,
                            std::size_t width, std::size_t size, std::uint32_t elements) {
    if (!width || schedule.size() > max_checked_slots) throw std::invalid_argument("invalid event schedule");
    FaultKey last = 0;
    for (const auto& e : events) {
        if (!e.slot || e.slot > schedule.size() || e.cell >= size ||
            (e.choice.branch != Transition::heating && e.choice.branch != Transition::cooling) ||
            e.choice.target == 0xffff || e.choice.target >= elements)
            throw std::invalid_argument("invalid batch event");
        const auto r = schedule[e.slot - 1];
        const auto x = e.cell % width, y = e.cell / width;
        const auto key = (static_cast<FaultKey>(e.slot) << 32) | e.cell;
        if (key <= last || x < r.x0 || x >= r.x1 || y < r.y0 || y >= r.y1)
            throw std::invalid_argument("unordered, duplicate or misplaced batch event");
        last = key;
    }
}

#if defined(__CUDACC__)
__host__ __device__
#endif
inline FaultKey event_fault(std::size_t slot, std::size_t cell, TransitionChoice actual,
                            const BatchEvent* events, std::size_t count) {
    std::size_t lo = 0, hi = count;
    while (lo < hi) {
        const auto mid = lo + (hi - lo) / 2;
        const auto& e = events[mid];
        if (e.slot < slot || (e.slot == slot && e.cell < cell)) lo = mid + 1;
        else hi = mid;
    }
    TransitionChoice expected{};
    if (lo < count && events[lo].slot == slot && events[lo].cell == cell)
        expected = events[lo].choice;
    const auto key = (static_cast<FaultKey>(slot) << 35) | (static_cast<FaultKey>(cell) << 3);
    if (actual.branch != expected.branch) return key | 5;
    if (actual.target != expected.target) return key | 6;
    return no_fault;
}

inline void check_batch_result(FaultKey key, std::size_t width) {
    if (key == no_fault) return;
    constexpr const char* fields[] = {"temperature", "capacity", "right", "above", "mass", "transition_branch", "transition_target"};
    const auto index = static_cast<std::uint32_t>(key >> 3);
    if (!width || (key & 7) >= 7) throw std::logic_error("invalid batch fault key");
    throw std::runtime_error("batch slot=" + std::to_string(key >> 35) +
                             " cell=(" + std::to_string(index % width) + "," +
                             std::to_string(index / width) + ") field=" + fields[key & 7]);
}

} // namespace oni_flux
