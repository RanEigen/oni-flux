#pragma once

#include <cfloat>
#include <cstdint>

namespace oni_flux {

struct GermCount {
    std::int32_t count;
    std::uint8_t id;
    bool operator==(const GermCount&) const = default;
};

// Nonnegative game counters only. Reject undefined conversions before commit.
#ifdef __CUDACC__
__host__ __device__
#endif
inline bool merge_germs(GermCount& resident, GermCount incoming,
                        const float* weights, unsigned types) {
    if (resident.count < 0 || incoming.count < 0) return false;
    if (resident.id == incoming.id) {
        if (incoming.count > INT32_MAX - resident.count) return false;
        resident.count += incoming.count;
    } else if (resident.id == 255) {
        resident = incoming;
    } else if (incoming.id != 255) {
        if (resident.id >= types || incoming.id >= types) return false;
        const float a = static_cast<float>(resident.count);
        const float b = static_cast<float>(incoming.count);
        const float lhs = weights[resident.id] * a;
        const float rhs = weights[incoming.id] * b;
        if (!(lhs >= 0 && lhs <= FLT_MAX && rhs >= 0 && rhs <= FLT_MAX)) return false;
        if (lhs > rhs) {
            if (rhs == 0) return false;
            const float remainder = b - (lhs / rhs) * a;
            if (!(remainder > -0x1p31f && remainder < 0x1p31f)) return false;
            const auto n = static_cast<std::int32_t>(remainder);
            if (n >= 0) resident.id = incoming.id;
            resident.count = n < 0 ? -n : n;
        }
    }
    return true;
}


// Signed debits are used by the pair sweep when a cell exports germs. This
// mirrors MergeDiseaseCounts for a negative incoming count; event batches keep
// using merge_germs and therefore remain nonnegative-only.
#ifdef __CUDACC__
__host__ __device__
#endif
inline bool merge_germs_signed(GermCount& resident, GermCount incoming,
                               const float* weights, unsigned types) {
    if (incoming.count >= 0)
        return merge_germs(resident, incoming, weights, types);
    if (resident.count < 0 || incoming.id == 255) return false;
    if (resident.id == incoming.id) {
        const std::int64_t sum = static_cast<std::int64_t>(resident.count) + incoming.count;
        if (sum < INT32_MIN || sum > INT32_MAX) return false;
        resident.count = static_cast<std::int32_t>(sum);
    } else if (resident.id == 255) {
        resident = incoming;
    } else {
        if (resident.id >= types || incoming.id >= types) return false;
        const float a = static_cast<float>(resident.count);
        const float b = static_cast<float>(incoming.count);
        const float lhs = weights[resident.id] * a;
        const float rhs = weights[incoming.id] * b;
        if (!(lhs >= 0 && lhs <= FLT_MAX && rhs >= -FLT_MAX && rhs < 0)) return false;
        const float remainder = b - (lhs / rhs) * a;
        if (!(remainder > -0x1p31f && remainder < 0x1p31f)) return false;
        const auto n = static_cast<std::int32_t>(remainder);
        if (n == INT32_MIN) return false;
        if (n >= 0) resident.id = incoming.id;
        resident.count = n < 0 ? -n : n;
    }
    return true;
}

// Offsets partition a stable, destination-grouped input. Zero indicates
// success, otherwise the one-based source position. Roll back this cell only.
#ifdef __CUDACC__
__host__ __device__
#endif
inline unsigned merge_germ_range(GermCount& cell, const GermCount* input, unsigned begin,
                                 unsigned end, const float* weights, unsigned types) {
    auto pending = cell;
    for (unsigned i = begin; i < end; ++i)
        if (!merge_germs(pending, input[i], weights, types)) return i + 1;
    cell = pending;
    return 0;
}

} // namespace oni_flux
