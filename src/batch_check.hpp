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

struct TemperatureTrace {
    std::span<const float> values;
    bool strict;
    double limit;
};

inline void validate_temperatures(TemperatureTrace trace, std::span<const ConductionRegion> schedule,
                                  std::size_t width, std::size_t height) {
    if (!std::isfinite(trace.limit) || trace.limit < 0)
        throw std::invalid_argument("invalid temperature tolerance");
    auto remaining = trace.values.size();
    for (const auto r : schedule) {
        if (!r.valid(width, height)) throw std::invalid_argument("invalid temperature region");
        const auto columns = r.x1 - r.x0, rows = r.y1 - r.y0;
        if (columns && rows > remaining / columns)
            throw std::invalid_argument("short temperature trace");
        remaining -= rows * columns;
    }
    if (remaining) throw std::invalid_argument("extra temperature samples");
    for (float t : trace.values)
        if (!std::isfinite(t) || t < 0) throw std::invalid_argument("invalid reference temperature");
}

struct TemperatureView {
    const float* values = nullptr;
    bool strict = true;
    double limit = 0;
};

#if defined(__CUDACC__)
__host__ __device__
#endif
inline FaultKey temperature_fault(TemperatureView trace, ConductionRegion region,
                                  std::size_t slot, std::size_t width, std::size_t i, float actual) {
    const auto x = i % width, y = i / width;
    if (!trace.values || x < region.x0 || x >= region.x1 || y < region.y0 || y >= region.y1)
        return no_fault;
    const auto offset = (y - region.y0) * (region.x1 - region.x0) + (x - region.x0);
    const float expected = trace.values[offset];
#if defined(__CUDA_ARCH__)
    const bool equal = __float_as_uint(actual) == __float_as_uint(expected);
#else
    const bool equal = std::bit_cast<std::uint32_t>(actual) == std::bit_cast<std::uint32_t>(expected);
#endif
    const double delta = static_cast<double>(actual) - expected;
    if (actual >= 0 && actual <= FLT_MAX &&
        (trace.strict ? equal : (delta >= -trace.limit && delta <= trace.limit))) return no_fault;
    // Cell indices are strictly below UINT32_MAX, so field seven cannot alias no_fault.
    return (static_cast<FaultKey>(slot) << 35) | (static_cast<FaultKey>(i) << 3) | 7;
}

struct EnergyTarget {
    double expected, tolerance;
};

inline void validate_energy(std::span<const EnergyTarget> targets, std::size_t slots) {
    if (!targets.empty() && targets.size() != slots)
        throw std::invalid_argument("wrong energy target count");
    for (auto t : targets)
        if (!std::isfinite(t.expected) || !std::isfinite(t.tolerance) || t.tolerance < 0)
            throw std::invalid_argument("invalid energy target");
}

inline constexpr unsigned energy_lanes = 256;

#if defined(__CUDACC__)
__host__ __device__
#endif
inline double lane_energy(const ConductionCell* cells, std::size_t size, unsigned lane) {
    double sum = 0;
    for (std::size_t i = lane; i < size; i += energy_lanes)
        sum += static_cast<double>(cells[i].capacity) * cells[i].temperature;
    return sum;
}

// UINT32_MAX is outside the grid. Aggregate failures sort after every cell
// of the same slot. Use field zero so the last slot cannot alias no_fault.
#if defined(__CUDACC__)
__host__ __device__
#endif
inline FaultKey energy_fault(EnergyTarget target, std::size_t slot, double total) {
    const double delta = total - target.expected;
    if (delta >= -target.tolerance && delta <= target.tolerance) return no_fault;
    return (static_cast<FaultKey>(slot) << 35) | (static_cast<FaultKey>(UINT32_MAX) << 3);
}

inline void check_batch_result(FaultKey key, std::size_t width) {
    if (key == no_fault) return;
    constexpr const char* fields[] = {"temperature", "capacity", "right", "above", "mass", "transition_branch", "transition_target", "temperature_delta"};
    const auto index = static_cast<std::uint32_t>(key >> 3);
    if (index == UINT32_MAX && (key & 7) == 0)
        throw std::runtime_error("batch slot=" + std::to_string(key >> 35) + " field=energy_residual");
    if (!width || index == UINT32_MAX) throw std::logic_error("invalid batch fault key");
    throw std::runtime_error("batch slot=" + std::to_string(key >> 35) +
                             " cell=(" + std::to_string(index % width) + "," +
                             std::to_string(index / width) + ") field=" + fields[key & 7]);
}

} // namespace oni_flux
