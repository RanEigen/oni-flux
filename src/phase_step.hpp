#pragma once

#include "conduction_contacts.hpp"
#include "transition_probe.hpp"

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

struct PhaseBalance {
    std::size_t changed = 0;
    long double capacity_delta_energy = 0;
    long double temperature_delta_energy = 0;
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

} // namespace oni_flux
