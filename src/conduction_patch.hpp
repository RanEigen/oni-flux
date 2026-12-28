#pragma once

#include "ordered_conduction.hpp"
#include "conduction_contacts.hpp"
#include "transition_probe.hpp"

#include <bit>
#include <cmath>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>

namespace oni_flux {

struct ResidentMaterial {
    float mass;
    std::uint16_t element;
    std::uint8_t insulation = 255;
    bool notify_melt = false;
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

// Inspect every target, including rules not occupied in the initial grid.
inline bool has_transition_targets(std::span<const TransitionRule> table) {
    for (const auto& rule : table)
        if (rule.lower != 0xffff || rule.higher != 0xffff) return true;
    return false;
}

inline bool can_batch_local(std::span<const ResidentMaterial> cells,
                            std::span<const TransitionRule> table) {
    if (cells.empty() || table.empty()) return false;
    for (const auto& cell : cells)
        if (cell.notify_melt || cell.element >= table.size()) return false;
    for (const auto& rule : table)
        if (!rule.local_only ||
            (rule.lower != 0xffff && (rule.lower >= table.size() || !std::isfinite(rule.low))) ||
            (rule.higher != 0xffff && (rule.higher >= table.size() || !std::isfinite(rule.high))))
            return false;
    return true;
}

// Only conduction reads neighbours, exclusively from the old snapshot.
// A separate pass must follow before the next rectangle can see new contacts.
#if defined(__CUDACC__)
__host__ __device__
#endif
inline TransitionChoice conduct_local_cell(const ConductionCell* input, ConductionCell* output,
                               ResidentMaterial* materials, const float* specific_heat,
                               const TransitionRule* table, std::uint32_t elements,
                               std::size_t width, ConductionRegion region, std::size_t i,
                               std::uint32_t* marks, std::uint32_t batch) {
    output[i] = input[i];
    const auto x = i % width, y = i / width;
    if (x < region.x0 || x >= region.x1 || y < region.y0 || y >= region.y1) return {};
    output[i].temperature = ordered_conduction_cell(input, i, width, region);
    auto rule = table[materials[i].element];
    rule.occupied = materials[i].mass > 0;
    const auto choice = transition_choice(rule, output[i].temperature, elements);
    if (choice.branch == Transition::none) return {};
    apply_local_hit(output, materials, specific_heat, {static_cast<std::uint32_t>(i), choice});
    marks[i] = batch;
    return choice;
}

// Keep the host-rounded log/exp path for a bare contact. For insulated edges
// the minimum must be taken before multiplying by the surface factors.
struct ContactPair {
    float bare, first, second, surface;
};

inline ContactPair make_contact_pair(ContactMaterial a, ContactMaterial b) {
    const auto valid = [](float x) { return std::isfinite(x) && x >= 0; };
    if (a.phase > 3 || b.phase > 3 || !valid(a.conductivity) || !valid(b.conductivity))
        throw std::invalid_argument("invalid contact pair");
    if (!a.conductivity || !b.conductivity) return {};
    a.insulation = b.insulation = 255;
    const float left = b.phase ? a.surface[b.phase - 1] : 1.f;
    const float right = a.phase ? b.surface[a.phase - 1] : 1.f;
    if (!valid(left) || !valid(right) || !valid(left * right))
        throw std::invalid_argument("invalid contact surface");
    return {detail::contact_factor(a, b), a.conductivity, b.conductivity, left * right};
}

#if defined(__CUDACC__)
__host__ __device__
#endif
inline float resident_contact(const ContactPair* pairs, std::size_t elements,
                              const ResidentMaterial& a, const ResidentMaterial& b) {
    const auto& pair = pairs[a.element * elements + b.element];
    if (a.insulation == 255 && b.insulation == 255) return pair.bare;
    const float x = a.insulation, y = b.insulation;
    const float first = (x * x * (1.f / 65025.f)) * pair.first;
    const float second = (y * y * (1.f / 65025.f)) * pair.second;
    return (second < first ? second : first) * pair.surface;
}

inline void validate_pair_table(std::span<const ResidentMaterial> materials, std::size_t elements,
                                std::span<const ContactPair> pairs, std::span<const TransitionRule> by_element) {
    if (materials.empty() || !elements || elements > 65535 || by_element.size() != elements ||
        pairs.size() != elements * elements)
        throw std::invalid_argument("invalid resident pair table");
    for (const auto& m : materials)
        if (m.element >= elements)
            throw std::invalid_argument("pair lookup requires valid material indices");
    for (const auto& p : pairs)
        for (float k : {p.bare, p.first, p.second, p.surface})
            if (!std::isfinite(k) || k < 0) throw std::invalid_argument("invalid resident conductance");
}

// Fixed material table. Each worker writes only its own outgoing
// contacts and rule. All temperature/capacity and element writes precede this pass.
#if defined(__CUDACC__)
__host__ __device__
#endif
inline void rebuild_local_cell(ConductionCell* cells, const ResidentMaterial* materials,
                               TransitionRule* rules, const TransitionRule* by_element,
                               const ContactPair* pairs, std::size_t elements, std::size_t width,
                               std::size_t size, std::size_t i) {
    const auto& material = materials[i];
    rules[i] = by_element[material.element];
    rules[i].occupied = material.mass > 0;
    auto& cell = cells[i];
    cell.right = cell.capacity && i % width + 1 < width && cells[i + 1].capacity
        ? resident_contact(pairs, elements, material, materials[i + 1]) : 0.f;
    cell.above = cell.capacity && i < size - width && cells[i + width].capacity
        ? resident_contact(pairs, elements, material, materials[i + width]) : 0.f;
}

// Each hit owns its right and upper contacts. Only take over an incoming
// contact if its normal owner did not change in this batch. The preceding
// phase kernel has finished writing every element, capacity and batch mark.
#if defined(__CUDACC__)
__host__ __device__
#endif
inline void rebuild_hit_contacts(ConductionCell* cells, const ResidentMaterial* materials,
                                 TransitionRule* rules, const TransitionRule* by_element,
                                 const ContactPair* pairs, std::size_t elements, std::size_t width,
                                 std::size_t size, std::size_t i,
                                 const std::uint32_t* marks, std::uint32_t batch) {
    rebuild_local_cell(cells, materials, rules, by_element, pairs, elements, width, size, i);
    if (i % width && marks[i - 1] != batch) {
        cells[i - 1].right = cells[i - 1].capacity && cells[i].capacity
            ? resident_contact(pairs, elements, materials[i - 1], materials[i]) : 0.f;
    }
    if (i >= width && marks[i - width] != batch) {
        cells[i - width].above = cells[i - width].capacity && cells[i].capacity
            ? resident_contact(pairs, elements, materials[i - width], materials[i]) : 0.f;
    }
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
