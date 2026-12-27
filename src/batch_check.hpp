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

inline void check_batch_result(FaultKey key, std::size_t width) {
    if (key == no_fault) return;
    constexpr const char* fields[] = {"temperature", "capacity", "right", "above", "mass"};
    const auto index = static_cast<std::uint32_t>(key >> 3);
    if (!width || (key & 7) >= 5) throw std::logic_error("invalid batch fault key");
    throw std::runtime_error("batch slot=" + std::to_string(key >> 35) +
                             " cell=(" + std::to_string(index % width) + "," +
                             std::to_string(index / width) + ") field=" + fields[key & 7]);
}

} // namespace oni_flux
