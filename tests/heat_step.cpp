#include "phase_step.hpp"
#include "transition_probe.hpp"
#include "substep_clock.hpp"
#include "conduction_contacts.hpp"
#include "ordered_conduction.hpp"
#include "heat_step.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

namespace {

using Grid = std::vector<double>;
using oni_flux::heat_step;

void check(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

void exact(const Grid& actual, const Grid& expected) {
    check(actual.size() == expected.size(), "size mismatch");
    for (std::size_t i = 0; i < actual.size(); ++i) {
        check(std::bit_cast<std::uint64_t>(actual[i]) == std::bit_cast<std::uint64_t>(expected[i]),
              "temperature bit mismatch at cell " + std::to_string(i));
    }
}

void reject(std::size_t width, Grid t, Grid c, double g, double dt, Grid conductivity = {}) {
    try {
        (void)heat_step(width, t, c, g, dt, conductivity);
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("invalid heat input accepted");
}

long double energy(const Grid& t, const Grid& c) {
    long double sum = 0;
    for (std::size_t i = 0; i < t.size(); ++i) {
        sum += static_cast<long double>(c[i]) * t[i];
    }
    return sum;
}

void material_faces() {
    using namespace oni_flux;
    ConductionCell cells[] = {{300, 1, 0, 0}, {400, 2, 0, 0}};
    ContactMaterial m[] = {{1, {1, 1, 2}, 1, 255}, {4, {3, 1, 1}, 3, 255}};
    prepare_contacts(2, cells, m);
    check(cells[0].right == 12 && cells[0].above == 0 && cells[1].right == 0, "geometric contact");
    m[1].insulation = 85;
    prepare_contacts(1, cells, m);
    const float insulated = cells[0].above;
    check(cells[0].right == 0 && std::abs(insulated - 8.f / 3) < 1e-6f, "insulated contact");
    std::swap(m[0], m[1]);
    prepare_contacts(2, cells, m);
    check(cells[0].right == insulated, "asymmetric contact");
    m[0].insulation = 0;
    prepare_contacts(2, cells, m);
    check(cells[0].right == 0, "blocked contact");
    m[0].surface[0] = std::numeric_limits<float>::infinity();
    try {
        prepare_contacts(2, cells, m);
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("nonfinite contact accepted");
}

void ordered_contacts() {
    using oni_flux::ConductionCell;
    using oni_flux::ordered_conduction_cell;
    ConductionCell pair[] = {{300, 1, 1000, 0}, {400, 2, 0, 0}};
    const auto cold = ordered_conduction_cell(pair, 0, 2, 2);
    const auto hot = ordered_conduction_cell(pair, 1, 2, 2);
    check(cold == 325 && hot == 387.5f && cold + 2 * hot == 1100, "quarter limit or energy");
    pair[1].temperature = std::nextafter(301.0f, 300.0f);
    check(ordered_conduction_cell(pair, 0, 2, 2) == 300, "sub-kelvin contact");
    pair[1].temperature = 301;
    check(ordered_conduction_cell(pair, 0, 2, 2) == 300.25f, "one kelvin threshold");
    pair[0].temperature = 0.5f;
    pair[0].right = 0;
    check(ordered_conduction_cell(pair, 0, 2, 2) == 1, "inactive edge clamp");
    pair[1].capacity = 0;
    check(ordered_conduction_cell(pair, 0, 2, 2) == 0.5f, "vacuum clamp");

    // Lower contact clamps 0.5 to 1 before the left contact adds 24.875.
    ConductionCell corner[] = {{}, {4, 1, 0, 0}, {100, 1, 100, 0}, {0.5f, 1, 0, 0}};
    check(ordered_conduction_cell(corner, 3, 2, 4) == 25.875f, "incoming contact order");
    ConductionCell cross[9]{};
    for (auto& cell : cross) cell = {400, 1, 100, 100};
    cross[4].temperature = 300;
    check(ordered_conduction_cell(cross, 4, 3, 9) == 400, "snapshot accumulation");
    check(ordered_conduction_cell(cross, 2, 3, 9) == 400, "region boundary");
}

void frame_clock() {
    oni_flux::SubstepClock clock;
    const auto bits = [&] { return std::bit_cast<std::uint32_t>(clock.remainder()); };
    check(clock.advance(0.4f, true) == 0 && bits() == 0, "startup skip");
    check(clock.advance(0.3f) == 1 && bits() == 0x3dccccce, "first partial frame");
    check(clock.advance(0.f) == 0 && clock.advance(-1.f) == 0 && bits() == 0x3dccccce,
          "paused frame changed carry");
    check(clock.advance(0.3f) == 2 && bits() == 0x33000000, "retained carry");
    check(clock.advance(0.05f) == 1 && bits() == 0, "short frame must reset carry");
    check(clock.advance(0.4f) == 2 && bits() == 0, "double step");
    check(clock.advance(1.f) == 5 && bits() == 0, "five steps");
    // Reference binary32 division rounds the quotient up to nine.
    check(clock.advance(std::bit_cast<float>(0x3fe66666u)) == 9 && bits() == 0xb4000000,
          "signed remainder rounded away");
    for (float bad : {std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN(),
                      std::numeric_limits<float>::max()}) {
        bool rejected = false;
        try {
            (void)clock.advance(bad);
        } catch (const std::invalid_argument&) {
            rejected = !std::isfinite(bad);
        } catch (const std::overflow_error&) {
            rejected = std::isfinite(bad);
        }
        check(rejected && bits() == 0xb4000000, "invalid duration changed clock");
    }
}

void transition_boundaries() {
    using namespace oni_flux;
    TransitionRule rule{270, 370, 1, 2, true};
    const auto at = [&](float t) { return transition_choice(rule, t, 3); };
    const float warmer = std::nextafter(373.f, 374.f);
    const float colder = std::nextafter(267.f, 266.f);
    check(at(373.f) == TransitionChoice{} && at(267.f) == TransitionChoice{}, "strict phase bounds");
    check(at(warmer) == TransitionChoice{Transition::heating, 2}, "heating target");
    check(at(colder) == TransitionChoice{Transition::cooling, 1}, "cooling target");
    check(warmer - 373.f < 0.001f && at(warmer) != at(373.f), "tolerance masks phase divergence");
    rule.occupied = false;
    check(at(warmer) == TransitionChoice{}, "massless transition");
    rule = {270, 370, 0xffff, 3, true};
    check(at(warmer) == TransitionChoice{} && at(colder) == TransitionChoice{}, "invalid targets");
}

void local_phase_changes() {
    using namespace oni_flux;
    constexpr auto absent = 0xffff;
    PhaseMaterial table[] = {
        {2, {1, {1, 1, 1}, 3, 255}, 0, 300, absent, 1, false, true},
        {4, {4, {1, 1, 1}, 2, 255}, 300, 0, 0, absent, true, false}
    };
    PhaseCell cells[] = {{1, 0, 255, false}, {1, 0, 255, false}, {2, 1, 255, false}};
    ConductionCell grid[] = {{400, 2, 1, 0}, {300, 2, 2, 0}, {290, 8, 0, 0}};
    // One hot neighbour pushes the middle cell over its heating threshold.
    const auto left = ordered_conduction_cell(grid, 0, 3, ConductionRegion{0, 0, 2, 1});
    grid[1].temperature = ordered_conduction_cell(grid, 1, 3, ConductionRegion{0, 0, 2, 1});
    grid[0].temperature = left;
    check(left == 390 && grid[1].temperature == 310, "pre-transition conduction");
    const auto energy = [&] {
        long double sum = 0;
        for (auto c : grid) sum += static_cast<long double>(c.capacity) * c.temperature;
        return sum;
    };
    const auto before = energy();
    table[1].local_cooling = false;
    bool stopped = false;
    try {
        (void)phase_step(3, {1, 0, 3, 1}, table, cells, grid);
    } catch (const std::domain_error&) {
        stopped = true;
    }
    check(stopped && cells[1].element == 0 && grid[1].temperature == 310 && energy() == before,
          "partial commit on unsupported event");
    table[1].local_cooling = true;
    const auto balance = phase_step(3, {1, 0, 3, 1}, table, cells, grid);
    check(balance.changed == 2 && cells[0].element == 0 && cells[1].element == 1 &&
          cells[2].element == 0, "regional material update");
    check(grid[1].temperature == 308.5f && grid[2].temperature == 291.5f &&
          grid[1].capacity == 4 && grid[2].capacity == 4, "phase temperatures and capacities");
    check(cells[0].mass == 1 && cells[1].mass == 1 && cells[2].mass == 2, "phase mass");
    check(grid[0].right == 2 && grid[1].right == 2, "stale boundary contact");
    check(balance.capacity_delta_energy == -540 && balance.temperature_delta_energy == 0 &&
          energy() - before == -540, "phase energy accounting");
    check(std::abs(ordered_conduction_cell(grid, 1, 3, 3) - 314.95f) < 0.00004f, "next conduction after phase change");
    // Isolate the heating branch so its nonzero temperature term cannot cancel.
    PhaseCell solo[] = {{1, 0, 255, true}};
    ConductionCell isolated[] = {{310, 2, 0, 0}};
    bool notified = false;
    try {
        (void)phase_step(1, {0, 0, 1, 1}, table, solo, isolated);
    } catch (const std::domain_error&) {
        notified = true;
    }
    check(notified && solo[0].element == 0 && isolated[0].temperature == 310, "melt notification");
    solo[0].notify_melt = false;
    table[1].contact.conductivity = -1;
    bool rejected = false;
    try {
        (void)phase_step(1, {0, 0, 1, 1}, table, solo, isolated);
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    check(rejected && solo[0].element == 0 && isolated[0].capacity == 2 &&
          isolated[0].temperature == 310, "partial commit on invalid contact");
    table[1].contact.conductivity = 4;
    const auto single = phase_step(1, {0, 0, 1, 1}, table, solo, isolated);
    check(single.changed == 1 && single.capacity_delta_energy == 620 &&
          single.temperature_delta_energy == -6 && isolated[0].temperature == 308.5f,
          "uncancelled energy terms");
}

void coupled_regions() {
    using namespace oni_flux;
    constexpr auto absent = 0xffff;
    const PhaseMaterial table[] = {
        {2, {1, {1, 1, 1}, 3, 255}, 0, 300, absent, 1, false, true},
        {4, {4, {1, 1, 1}, 2, 255}, 300, 0, 0, absent, true, false}
    };
    PhaseCell cells[] = {{1, 0, 255, false}, {1, 0, 255, true}, {2, 1, 255, false}};
    ConductionCell heat[] = {{400, 0, 0, 0}, {300, 0, 0, 0}, {290, 0, 0, 0}};
    const ConductionRegion first{0, 0, 2, 1}, second{1, 0, 3, 1};
    bool stopped = false;
    try {
        (void)advance_phase_region(3, first, table, cells, heat);
    } catch (const std::domain_error&) {
        stopped = true;
    }
    check(stopped && heat[0].temperature == 400 && heat[1].temperature == 300 &&
          cells[0].element == 0, "coupled retry would repeat conduction");
    cells[1].notify_melt = false;
    const auto a = advance_phase_region(3, first, table, cells, heat);
    check(a.changes == std::vector<PhaseChange>{{0, Transition::heating, 1},
                                                {1, Transition::heating, 1}},
          "first region change order");
    check(heat[0].temperature == 388.5f && heat[1].temperature == 308.5f &&
          heat[1].right == 4 && heat[2].temperature == 290, "first region commit");
    const auto b = advance_phase_region(3, second, table, cells, heat);
    check(b.changes == std::vector<PhaseChange>{{2, Transition::cooling, 0}},
          "second region change order");
    check(heat[0].temperature == 388.5f && heat[1].temperature == 304.8f &&
          heat[2].temperature == 293.35f && heat[1].right == 2,
          "overlap must consume new capacity and contact");

    // A single float increment can cause an event even inside a 0.001 K tolerance.
    PhaseCell edge[] = {{1, 0, 255, false}};
    ConductionCell isolated[] = {{303, 0, 0, 0}};
    const ConductionRegion one{0, 0, 1, 1};
    check(advance_phase_region(1, one, table, edge, isolated).changes.empty(), "threshold tie");
    isolated[0].temperature = std::nextafter(303.f, 304.f);
    check(advance_phase_region(1, one, table, edge, isolated).changes ==
          std::vector<PhaseChange>{{0, Transition::heating, 1}}, "threshold branch");

    // Fixed external reference run in docs/ordered-conduction.md.
    std::vector<PhaseCell> state;
    std::vector<ConductionCell> grid;
    long double initial = 0, phase_delta = 0, peak = 0;
    for (unsigned i = 0; i < 31 * 17; ++i) {
        const auto element = static_cast<std::uint16_t>(i % 2);
        const float mass = (i % 13) * 0.25f, temperature = 240 + (i * 71 % 1200) / 10.f;
        state.push_back({mass, element, 255, false});
        grid.push_back({temperature, 0, 0, 0});
        initial += static_cast<long double>(mass) * table[element].specific_heat * temperature;
    }
    constexpr ConductionRegion regions[] = {
        {1, 0, 21, 12}, {10, 3, 31, 17}, {0, 4, 17, 16}, {3, 2, 4, 3}
    };
    std::size_t changes = 0;
    for (unsigned pass = 0; pass < 10000; ++pass) {
        const auto result = advance_phase_region(31, regions[pass % 4], table, state, grid);
        changes += result.changes.size();
        phase_delta += result.capacity_delta_energy + result.temperature_delta_energy;
        long double total = 0;
        for (const auto& c : grid) total += static_cast<long double>(c.capacity) * c.temperature;
        const auto residual = std::abs(total - initial - phase_delta) / initial;
        if (!(residual <= 1e-7L))
            throw std::runtime_error("coupled energy residual at pass " + std::to_string(pass + 1));
        peak = std::max(peak, residual);
    }
    check(changes == 434, "coupled change count");
    std::cout << "coupled_passes=10000 changes=" << changes << " peak_relative_residual=" << peak << '\n';
}

void run() {
    coupled_regions();
    local_phase_changes();
    transition_boundaries();
    frame_clock();
    ordered_contacts();
    material_faces();
    // A 20 J transfer cools the first cell by 10 K and warms the second by 5 K.
    const Grid pair{340, 300};
    exact(heat_step(2, pair, Grid{2, 4}, 2, 0.25), {330, 305});
    exact(pair, {340, 300});
    // Harmonic mean of 1 and 3 is 1.5. Each side exchanges exactly 15 J.
    exact(heat_step(2, pair, Grid{2, 4}, 1, 0.25, Grid{1, 3}), {332.5, 303.75});
    exact(heat_step(1, Grid{300, 340}, Grid{4, 2}, 1, 0.25, Grid{3, 1}), {303.75, 332.5});
    exact(heat_step(2, pair, Grid{2, 4}, 1, 1, Grid{0, 3}), pair);
    exact(heat_step(2, pair, Grid{2, 4}, 1, 1, Grid{2, 2}), {300, 320});
    reject(2, pair, {2, 4}, 1, 1, {3, 3});
    reject(2, pair, {2, 4}, 1, 1, {1});
    reject(2, pair, {2, 4}, 1, 0, {-1, 0});
    reject(2, pair, {2, 4}, 1, 1, {1, std::numeric_limits<double>::quiet_NaN()});
    reject(3, {300, 340, 300}, {4, 2, 4}, 1, 1, {1, 3, 1});
    // The two-cell discrete temperature difference decays by 5/8 per step.
    Grid transient = pair;
    long double difference = 40;
    for (int step = 1; step <= 1000; ++step) {
        transient = heat_step(2, transient, Grid{2, 4}, 2, 0.25);
        difference *= 0.625L;
        const long double expected[] = {(940 + 2 * difference) / 3, (940 - difference) / 3};
        for (std::size_t i = 0; i < transient.size(); ++i) {
            if (!(std::abs(transient[i] - expected[i]) <= 1e-10L)) {
                throw std::runtime_error("temperature discrepancy at step " + std::to_string(step)
                                         + " cell " + std::to_string(i));
            }
        }
    }
    exact(heat_step(1, pair, Grid{2, 4}, 2, 0.25), {330, 305});
    exact(heat_step(2, pair, Grid{2, 4}, 0, 1), pair);
    exact(heat_step(2, pair, Grid{2, 4}, 1, 0), pair);
    exact(heat_step(3, Grid{400, 0, 200}, Grid{1, 0, 1}, 2, 1), {400, 0, 200});
    exact(heat_step(3, Grid{300, 300, 380, 300, 300, 300}, Grid(6, 1), 1, 0.25),
          {300, 320, 340, 300, 300, 320});
    exact(heat_step(3, Grid(9, 300), Grid(9, 1), 1, 0.25), Grid(9, 300));
    reject(3, Grid(9, 300), Grid(9, 1), 1, std::nextafter(0.25, 1.0));
    reject(0, pair, {1, 1}, 1, 1);
    reject(3, pair, {1, 1}, 1, 1);
    reject(2, pair, {1}, 1, 1);
    reject(1, {}, {}, 1, 1);
    for (double bad : {-1.0, std::numeric_limits<double>::infinity(),
                       std::numeric_limits<double>::quiet_NaN()}) {
        reject(1, {bad}, {1}, 1, 0);
        reject(1, {300}, {bad}, 1, 0);
        reject(1, {300}, {1}, bad, 1);
        reject(1, {300}, {1}, 1, bad);
    }

    Grid t{400, 300, 280, 310, 250, 305, 275, 290, 350, 280, 300, 330};
    const Grid c{1, 2, 4, 3, 2, 1, 3, 1, 4, 1, 2, 1};
    const auto initial = energy(t, c);
    const auto equilibrium = initial / energy(Grid(t.size(), 1), c);
    long double peak = 0;
    for (int step = 1; step <= 10000; ++step) {
        t = heat_step(4, t, c, 1, 0.125);
        for (std::size_t i = 0; i < t.size(); ++i) {
            if (!(t[i] >= 250 && t[i] <= 400)) {
                throw std::runtime_error("temperature bound at step " + std::to_string(step)
                                         + " cell " + std::to_string(i));
            }
        }
        peak = std::max(peak, std::abs(energy(t, c) - initial));
        check(peak <= 1e-12L * initial, "energy drift at step " + std::to_string(step));
    }
    long double error = 0;
    for (double value : t) error = std::max(error, std::abs(value - equilibrium));
    check(error <= 1e-9L, "equilibrium temperature error");
    std::cout << "steps=10000 peak_energy_error_J=" << peak
              << " final_max_error_K=" << error << '\n';
}

} // namespace

int main() {
    try {
        run();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
