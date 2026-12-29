#pragma once

#include "conduction_contacts.hpp"
#include "transition_probe.hpp"

#include <algorithm>
#include <span>
#include <string>
#include <vector>

namespace oni_flux {

// Restricted headless model: no ore, melt notifications, visible freeze drops
// or falling liquid. The caller must mark any non-local branch as unsupported.
struct PhaseMaterial {
    float specific_heat;
    ContactMaterial contact;
    float low, high;
    std::uint16_t lower, higher;
    bool local_cooling, local_heating;
};

struct PhaseCell {
    float mass;
    std::uint16_t element;
    std::uint8_t insulation;
    bool notify_melt;
};

struct PhaseChange {
    std::size_t cell;
    Transition branch;
    std::uint16_t target;
    bool operator==(const PhaseChange&) const = default;
};

struct PhaseBalance {
    std::size_t changed = 0;
    long double capacity_delta_energy = 0;
    long double temperature_delta_energy = 0;
    std::vector<PhaseChange> changes;
    ClampEnergy clamps;

    [[nodiscard]] long double net_energy_input() const {
        return capacity_delta_energy + temperature_delta_energy + clamps.added - clamps.removed;
    }
};

// Apply at most one transition per cell, immediately after a conduction pass.
// Stage all changes so an unsupported branch or invalid contact leaves the
// caller's entire grid untouched. Rebuild both sides of region boundaries.
inline PhaseBalance phase_step(std::size_t width, ConductionRegion region,
                               std::span<const PhaseMaterial> table,
                               std::span<PhaseCell> state, std::span<ConductionCell> heat) {
    if (!width || state.empty() || state.size() != heat.size() || state.size() % width ||
        !region.valid(width, state.size() / width) || table.empty() || table.size() > 65535)
        throw std::invalid_argument("invalid phase grid or material table");

    PhaseBalance balance;
    std::vector<ConductionCell> next(heat.begin(), heat.end());
    std::vector<std::uint16_t> elements(state.size());
    const auto valid = [](float v) { return std::isfinite(v) && v >= 0; };
    for (std::size_t i = 0; i < state.size(); ++i) {
        const auto& cell = state[i];
        const auto& old = heat[i];
        if (cell.element >= table.size() || !valid(cell.mass) || !valid(old.temperature))
            throw std::invalid_argument("invalid phase cell");
        const auto& source = table[cell.element];
        if (!valid(source.specific_heat) || !valid(old.capacity) ||
            old.capacity != cell.mass * source.specific_heat)
            throw std::invalid_argument("inconsistent phase capacity");
        elements[i] = cell.element;
        const auto x = i % width, y = i / width;
        if (cell.mass == 0 || x < region.x0 || x >= region.x1 || y < region.y0 || y >= region.y1)
            continue;
        if ((source.lower != 0xffff && !std::isfinite(source.low)) ||
            (source.higher != 0xffff && !std::isfinite(source.high)))
            throw std::invalid_argument("nonfinite phase threshold");
        const TransitionRule rule{source.low, source.high, source.lower, source.higher, true};
        const auto choice = transition_choice(rule, old.temperature, table.size());
        if (choice.branch == Transition::none) continue;
        const bool heating = choice.branch == Transition::heating;
        if (heating ? (!source.local_heating || cell.notify_melt) : !source.local_cooling)
            throw std::domain_error("phase event required at cell " + std::to_string(i));

        auto& target = next[i];
        elements[i] = choice.target;
        target.temperature += heating ? -1.5f : 1.5f;
        target.capacity = cell.mass * table[choice.target].specific_heat;
        if (!valid(target.capacity) || !valid(target.temperature))
            throw std::invalid_argument("invalid phase result");
        // Decompose C' T' - C T without assuming a latent heat model.
        balance.capacity_delta_energy += (static_cast<long double>(target.capacity) - old.capacity)
                                       * old.temperature;
        balance.temperature_delta_energy += static_cast<long double>(target.capacity)
                                          * (static_cast<long double>(target.temperature) - old.temperature);
        balance.changes.push_back({i, choice.branch, choice.target});
        ++balance.changed;
    }
    if (balance.changed == 0) return balance;
    std::vector<ContactMaterial> contacts(state.size());
    for (std::size_t i = 0; i < state.size(); ++i) {
        contacts[i] = table[elements[i]].contact;
        contacts[i].insulation = state[i].insulation;
    }
    prepare_contacts(width, next, contacts);
    for (std::size_t i = 0; i < state.size(); ++i) {
        state[i].element = elements[i];
        heat[i] = next[i];
    }
    return balance;
}

// One scheduled region. Use the committed output for the next region, even
// when rectangles overlap. A failed phase pass must not double-apply heat on retry.
inline PhaseBalance advance_phase_region(std::size_t width, ConductionRegion region,
                                         std::span<const PhaseMaterial> table,
                                         std::span<PhaseCell> state,
                                         std::span<ConductionCell> heat) {
    if (!width || state.empty() || state.size() != heat.size() || state.size() % width ||
        !region.valid(width, state.size() / width))
        throw std::invalid_argument("invalid coupled grid");

    std::vector<ConductionCell> snapshot(heat.size());
    std::vector<ContactMaterial> contacts(heat.size());
    for (std::size_t i = 0; i < state.size(); ++i) {
        const auto& cell = state[i];
        if (cell.element >= table.size() || !std::isfinite(cell.mass) || cell.mass < 0 ||
            !std::isfinite(heat[i].temperature) || heat[i].temperature < 0)
            throw std::invalid_argument("invalid coupled cell");
        const auto& material = table[cell.element];
        const float capacity = cell.mass * material.specific_heat;
        if (!std::isfinite(capacity) || material.specific_heat < 0)
            throw std::invalid_argument("invalid coupled capacity");
        snapshot[i] = {heat[i].temperature, capacity, 0, 0};
        contacts[i] = material.contact;
        contacts[i].insulation = cell.insulation;
    }
    prepare_contacts(width, snapshot, contacts);
    auto next = snapshot;
    ClampEnergy clamps;
    for (auto y = region.y0; y < region.y1; ++y) {
        for (auto x = region.x0; x < region.x1; ++x) {
            const auto i = y * width + x;
            next[i].temperature = ordered_conduction_cell(snapshot.data(), i, width, region, &clamps);
        }
    }
    auto balance = phase_step(width, region, table, state, next);
    balance.clamps = clamps;
    std::copy(next.begin(), next.end(), heat.begin());
    return balance;
}

} // namespace oni_flux
