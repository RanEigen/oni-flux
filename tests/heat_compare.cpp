#include "batch_check.hpp"
#include "phase_step.hpp"
#include "conduction_patch.hpp"
#include "transition_probe.hpp"
#include "substep_clock.hpp"
#include "conduction_contacts.hpp"
#include "ordered_conduction.hpp"
#ifdef ONI_HEAT_HEADER
#include ONI_HEAT_HEADER
#endif
#include <cstddef>
#include <type_traits>
#include "heat_step.hpp"
#include "frame_inputs.hpp"
#include "native_support.hpp"
#ifdef ONI_TEST_CUDA
#include "cuda_heat.hpp"
#else
#include "heat_cell.hpp"
#endif

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <limits>
#include <utility>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

using Grid = std::vector<double>;

double tolerance(std::string_view text) {
    double value = 0;
    const auto end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, value);
    if (result.ec != std::errc{} || result.ptr != end || !std::isfinite(value) || value < 0)
        throw std::invalid_argument("expected finite nonnegative absolute tolerance in K");
    return value;
}

long double energy(const Grid& t, const Grid& c) {
    long double sum = 0;
    for (std::size_t i = 0; i < t.size(); ++i) sum += static_cast<long double>(t[i]) * c[i];
    return sum;
}

void compare(std::size_t width, Grid t, const Grid& c, double dt, int steps, double limit, bool strict,
             const Grid& conductivity = {}) {
    const auto size = t.size();
    const auto height = size / width;
    std::size_t changed = 0;
    double max_change = 0;
    const auto initial = energy(t, c);
    constexpr double g = 1;
    Grid candidate = t;
#ifdef ONI_TEST_CUDA
    oni_flux::CudaHeat device(width, t, c, g, dt, conductivity);
#else
    Grid next(size);
#endif
    double max_error = 0;
    long double peak_drift = 0;
    bool identical = true;
    for (int step = 1; step <= steps; ++step) {
        auto reference = oni_flux::heat_step(width, t, c, g, dt, conductivity);
        if (step == 1) {
            for (std::size_t i = 0; i < size; ++i) {
                changed += reference[i] != t[i];
                max_change = std::max(max_change, std::abs(reference[i] - t[i]));
            }
        }
        t.swap(reference);
#ifdef ONI_TEST_CUDA
        device.advance();
        device.download(candidate);
#else
        for (std::size_t i = 0; i < size; ++i)
            next[i] = oni_flux::detail::heat_cell(i, width, size, candidate.data(), c.data(), g * dt,
                                                  conductivity.empty() ? nullptr : conductivity.data());
        candidate.swap(next);
#endif
        for (std::size_t i = 0; i < size; ++i) {
            const auto a = std::bit_cast<std::uint64_t>(t[i]);
            const auto b = std::bit_cast<std::uint64_t>(candidate[i]);
            const double error = std::abs(t[i] - candidate[i]);
            const bool failed = !std::isfinite(candidate[i]) || candidate[i] < 0 ||
                                (strict ? a != b : error > limit);
            if ((a != b && identical) || failed) {
                std::cout << (failed ? "failure" : "first_bit_difference") << " width=" << width
                          << " step=" << step << " cell=(" << i % width << ',' << i / width
                          << ") field=temperature cpu_bits=" << std::hex << a
                          << " candidate_bits=" << b << std::dec << " error_K=" << error << '\n';
            }
            if (failed) throw std::runtime_error("temperature comparison failed");
            identical &= a == b;
            max_error = std::max(max_error, error);
        }
        peak_drift = std::max(peak_drift, std::abs(energy(candidate, c) - initial) / (initial > 0 ? initial : 1));
        if (peak_drift > 1e-12L)
            throw std::runtime_error("energy drift at step " + std::to_string(step));
    }
    std::cout << width << 'x' << height << " steps=" << steps << " bit_equal=" << identical
              << " first_step_changed=" << changed << " max_change_K=" << max_change
              << " max_error_K=" << max_error << " max_relative_energy_drift=" << peak_drift << '\n';
}

// Diagnostics only. Neither relative error nor ULP distance relaxes the gate.
struct TemperatureDrift {
    struct Peak {
        double value = 0;
        std::size_t pass = 0, cell = 0;

        void observe(double error, std::size_t p, std::size_t i) {
            if (error > value) *this = {error, p, i};
        }
    };
    Peak absolute, relative, ulps;

    void observe(float reference, float actual, std::size_t pass, std::size_t cell) {
        if (!std::isfinite(reference) || !std::isfinite(actual) || reference < 0 || actual < 0)
            throw std::invalid_argument("invalid temperature for drift measurement");
        if (actual == reference) return;
        const double error = std::abs(double(actual) - reference);
        absolute.observe(error, pass, cell);
        relative.observe(reference == 0 ? std::numeric_limits<double>::infinity() : error / reference,
                         pass, cell);
        // Nonnegative binary32 encodings are monotone after collapsing signed zero.
        const auto a = std::bit_cast<std::uint32_t>(reference) & 0x7fffffffu;
        const auto b = std::bit_cast<std::uint32_t>(actual) & 0x7fffffffu;
        ulps.observe(a > b ? a - b : b - a, pass, cell);
    }

    void print(std::size_t width) const {
        const auto show = [width](const char* name, Peak p) {
            std::cout << ' ' << name << '=' << p.value;
            if (p.pass) std::cout << " pass=" << p.pass << " cell=(" << p.cell % width << ',' << p.cell / width << ')';
        };
        const auto precision = std::cout.precision(17);
        show("peak_abs_K", absolute);
        show("peak_relative", relative);
        show("peak_ulp", ulps);
        std::cout.precision(precision);
    }
};

void check_threshold_drift() {
    using namespace oni_flux;
    TemperatureDrift boundary;
    boundary.observe(-0.f, 0.f, 1, 0);
    if (boundary.ulps.value != 0 || boundary.relative.value != 0)
        throw std::runtime_error("signed zero drift");
    boundary.observe(-0.f, std::numeric_limits<float>::denorm_min(), 2, 1);
    if (boundary.ulps.value != 1 || !std::isinf(boundary.relative.value))
        throw std::runtime_error("zero reference drift");
    boundary.observe(std::nextafter(256.f, 0.f), 256.f, 3, 2);
    if (boundary.ulps.value != 1 || boundary.ulps.pass != 2 || boundary.absolute.pass != 3)
        throw std::runtime_error("binade boundary or peak tie");

    // Intentional input perturbation, separate from backend parity checks.
    std::array<ConductionCell, 2> baseline{{{300, 1, 1, 0}, {301, 1, 0, 0}}};
    auto perturbed = baseline;
    perturbed[1].temperature = std::nextafter(301.f, 300.f);
    const auto step = [](auto& grid) {
        const auto old = grid;
        for (std::size_t i = 0; i < 2; ++i)
            grid[i].temperature = ordered_conduction_cell(old.data(), i, 2, 2);
    };
    TemperatureDrift drift;
    for (std::size_t pass = 1; pass <= 10000; ++pass) {
        step(baseline);
        step(perturbed);
        for (std::size_t i = 0; i < 2; ++i)
            drift.observe(baseline[i].temperature, perturbed[i].temperature, pass, i);
    }
    if (drift.absolute.pass != 1 || drift.absolute.cell != 0 || drift.ulps.value != 6554 ||
        baseline[0].temperature != 300.2f || perturbed[0].temperature != 300.f)
        throw std::runtime_error("unexpected conduction threshold trajectory");
    std::cout << "host_sensitivity initial_ulp=1 passes=10000";
    drift.print(2);
    std::cout << " final_abs_K=" << double(baseline[0].temperature) - perturbed[0].temperature << '\n';
}

// Three isolated pairs. After the first pass all gaps are below 1 K.
// Frozen binary32 outputs cross-checked against the external conduction sweep.
void check_threshold_batch(bool strict, double limit) {
    using namespace oni_flux;
    constexpr std::size_t width = 6, passes = 10000;
    const float below = std::nextafter(301.f, 300.f);
    const float above = std::nextafter(301.f, 302.f);
    std::array<ConductionCell, width> cells{{
        {300, 1, 1, 0}, {below, 1, 0, 0}, {300, 1, 1, 0},
        {301, 1, 0, 0}, {300, 1, 1, 0}, {above, 1, 0, 0}}};
    const float expected[] = {300, below, 300.2f, 300.8f, 300.2f, 300.800018310546875f};
    std::vector<float> samples;
    samples.reserve(width * passes);
    for (std::size_t i = 0; i < passes; ++i)
        samples.insert(samples.end(), std::begin(expected), std::end(expected));

    const TransitionRule inert{0, 0, 0xffff, 0xffff, true, true};
    const TransitionRule table[] = {inert, inert};
    auto active = inert;
    active.higher = 0;
    if (has_transition_targets(table) || !has_transition_targets({&active, 1}))
        throw std::runtime_error("wrong static heating classification");
    active.higher = 0xffff;
    active.lower = 0;
    active.occupied = false;
    const TransitionRule mixed[] = {inert, active};
    if (!has_transition_targets(mixed)) throw std::runtime_error("missed dormant cooling target");

    ResidentMaterial materials[] = {{1, 0}, {1, 0}, {1, 1}, {1, 1}, {1, 0}, {1, 0}};
    const float cp[] = {1, 1};
    const std::vector<ConductionRegion> schedule(passes, {0, 0, width, 1});
    const TemperatureTrace trace{samples, strict, limit};
    validate_temperatures(trace, schedule, width, 1);
#ifdef ONI_TEST_CUDA
    const ContactPair pairs[] = {{1, 1, 1, 1}, {}, {}, {1, 1, 1, 1}};
    const std::vector<TransitionRule> rules(width, inert);
    CudaConduction device(width, cells, rules, 2, materials, cp, pairs, table);
    device.compare_local_events(schedule, {}, trace);
    device.download(cells);
#else
    std::uint32_t marks[width]{};
    for (std::size_t slot = 1; slot <= passes; ++slot) {
        const auto old = cells;
        const auto region = schedule[slot - 1];
        const TemperatureView view{samples.data() + (slot - 1) * width, strict, limit};
        for (std::size_t i = 0; i < width; ++i) {
            const auto choice = conduct_local_cell(old.data(), cells.data(), materials, cp,
                                                   table, 2, width, region, i, marks, slot);
            check_batch_result(event_fault(slot, i, choice, nullptr, 0), width);
            check_batch_result(temperature_fault(view, region, slot, width, i, cells[i].temperature), width);
        }
    }
#endif
    for (std::size_t i = 0; i < width; ++i) {
        if (cells[i].capacity != 1 || cells[i].above != 0 || cells[i].right != (i % 2 == 0))
            throw std::runtime_error("static contact changed");
    }
    std::cout << "threshold_batch passes=" << passes << " samples=" << samples.size() << " events=0\n";
}

struct TransitionProbe {
    std::vector<oni_flux::TransitionRule> rules;
    std::uint32_t element_count = 0;
};

std::size_t run_ordered(std::size_t width, std::vector<oni_flux::ConductionCell>& cells,
                 double limit, bool strict, bool regression,
                 std::span<const oni_flux::ConductionRegion> regions = {}, std::uint32_t substeps = 1,
                 const TransitionProbe& probe = {}) {
    using namespace oni_flux;
    const auto count = cells.size();
    const auto total = [](const auto& grid) {
        long double value = 0;
        for (const auto& cell : grid) value += static_cast<long double>(cell.capacity) * cell.temperature;
        return value;
    };
    const long double initial = total(cells);
    ClampEnergy clamps;
    const auto per_step = std::max<std::size_t>(1, regions.size());
    const std::size_t steps = regression ? 10000 : per_step * substeps;
    const auto original = regression || regions.empty() ? std::vector<ConductionCell>{} : cells;
    std::size_t candidates = 0;
    float max_change = 0;
    long double peak = 0;
    std::vector<float> next(count);
#ifdef ONI_TEST_CUDA
    if (regression) {
        ConductionCell corner[] = {{}, {4, 1, 0, 0}, {100, 1, 100, 0}, {0.5f, 1, 0, 0}};
        CudaConduction order(2, corner);
        order.advance();
        order.download(corner);
        if (corner[3].temperature != 25.875f)
            throw std::runtime_error("ordered step=1 cell=(1,1) field=temperature contact order");
    }
    CudaConduction device(width, cells, probe.rules, probe.element_count);
    auto result = cells;
    TemperatureDrift drift;
    bool first = true;
#else
    (void)limit;
    (void)strict;
    const auto& result = cells;
#endif
    for (std::size_t step = 1; step <= steps; ++step) {
        const auto region = regions.empty() ? ConductionRegion{0, 0, width, count / width}
                                            : regions[(step - 1) % regions.size()];
        if (!region.valid(width, count / width)) throw std::invalid_argument("invalid conduction region");
        for (std::size_t i = 0; i < count; ++i)
            next[i] = ordered_conduction_cell(cells.data(), i, width, region, regression ? nullptr : &clamps);
        for (std::size_t i = 0; i < count; ++i) {
            if (!std::isfinite(next[i]) || next[i] < 0) throw std::runtime_error("invalid ordered temperature");
            if (!regression && step == steps) {
                const auto& start = regions.empty() ? cells : original;
                max_change = std::max(max_change, std::abs(next[i] - start[i].temperature));
            }
            cells[i].temperature = next[i];
        }
#ifdef ONI_TEST_CUDA
        device.advance(region);
        device.download(result);
#endif
        if (!probe.rules.empty()) {
#ifdef ONI_TEST_CUDA
            auto hits = device.scan(region);
#else
            // Reverse the order to exercise reconstruction independently of thread order.
            std::vector<TransitionHit> hits;
            for (auto y = region.y1; y > region.y0; --y) {
                for (auto x = region.x1; x > region.x0; --x) {
                    const auto i = (y - 1) * width + x - 1;
                    const auto c = transition_choice(probe.rules[i], result[i].temperature, probe.element_count);
                    if (c.branch != Transition::none)
                        hits.push_back({static_cast<std::uint32_t>(i), c});
                }
            }
#endif
            std::sort(hits.begin(), hits.end(), [](const auto& a, const auto& b) { return a.cell < b.cell; });
            auto hit = hits.begin();
            for (auto y = region.y0; y < region.y1; ++y) {
                for (auto x = region.x0; x < region.x1; ++x) {
                    const auto i = y * width + x;
                    const auto choice = transition_choice(probe.rules[i], next[i], probe.element_count);
                    const float actual = result[i].temperature;
                    if (!std::isfinite(actual) || actual < 0) continue; // Numeric check below.
                    const auto other = hit != hits.end() && hit->cell == i ? (hit++)->choice : TransitionChoice{};
                    const bool mismatch = choice != other;
                    const bool candidate = choice.branch != Transition::none;
                    if (mismatch || (candidate && candidates == 0)) {
                        std::cout << (mismatch ? "transition_mismatch" : "first_candidate")
                                  << " step=" << 1 + (step - 1) / per_step
                                  << " region=" << 1 + (step - 1) % per_step
                                  << " cell=(" << x << ',' << y << ") field=transition"
                                  << " branch=" << static_cast<int>(choice.branch)
                                  << " target=" << choice.target << " temperature_bits="
                                  << std::bit_cast<std::uint32_t>(next[i]) << '\n';
                    }
                    if (mismatch) {
                        std::cout << "device_branch=" << static_cast<int>(other.branch)
                                  << " device_target=" << other.target << " device_temperature_bits="
                                  << std::bit_cast<std::uint32_t>(actual) << '\n';
                        throw std::runtime_error("discrete transition divergence");
                    }
                    candidates += candidate;
                }
            }
            if (hit != hits.end()) throw std::runtime_error("duplicate or out-of-region transition");
        }
#ifdef ONI_TEST_CUDA
        for (std::size_t i = 0; i < count; ++i) {
            const float actual = result[i].temperature;
            const auto a = std::bit_cast<std::uint32_t>(next[i]);
            const auto b = std::bit_cast<std::uint32_t>(actual);
            const bool fail = !std::isfinite(actual) || actual < 0 ||
                              (strict ? a != b : std::abs(double(actual) - next[i]) > limit);
            if ((first && a != b) || fail) {
                std::cout << "ordered step=" << (regression ? step : 1 + (step - 1) / per_step);
                if (!regions.empty()) std::cout << " region=" << 1 + (step - 1) % regions.size();
                std::cout << " cell=(" << i % width << ',' << i / width
                          << ") field=temperature cpu_bits=" << a << " candidate_bits=" << b << '\n';
                first = false;
            }
            if (std::isfinite(actual) && actual >= 0) drift.observe(next[i], actual, step, i);
            if (fail) {
                drift.print(width);
                std::cout << '\n';
                throw std::runtime_error("ordered device temperature mismatch");
            }
        }

        if (step == steps) {
            std::cout << "ordered_drift passes=" << step;
            drift.print(width);
            std::cout << '\n';
        }
#endif
        if (!regression) {
            if (step != steps) continue;
            if (!probe.rules.empty())
                std::cout << "transition_candidates=" << candidates << " transitions_applied=0\n";
            if (!regions.empty()) std::cout << "regions=" << regions.size() << ' ';
            std::cout << "ordered_region steps=" << substeps << " max_change_K=" << max_change
                      << " energy_delta=" << total(result) - initial << '\n';
            const auto precision = std::cout.precision(std::numeric_limits<long double>::max_digits10);
            std::cout << "cpu_clamp_added=" << clamps.added << " cpu_clamp_removed=" << clamps.removed
                      << " cpu_energy_residual=" << (total(cells) - initial) - (clamps.added - clamps.removed)
                      << " backend_energy_gap=" << total(result) - total(cells) << std::endl;
            std::cout.precision(precision);
            return candidates;
        }
        peak = std::max(peak, std::abs(total(result) - initial) / initial);
        if (peak > 1e-6L) throw std::runtime_error("ordered energy drift at step " + std::to_string(step));
        const char* expected = nullptr;
        if (!regions.empty()) {
            switch (step) {
            case 1: expected = "e881a1166fe5cf96717833aaade650b208e6e33c1a8745c66ec3f1187fc40202"; break;
            case 2: expected = "39823e60e0cf10d2be1dfc557d098c03875c39d46af8fcfe5ea013a4ad61787f"; break;
            case 10: expected = "fe0332cd40347e9c31bb28f4ed93c452d8606ac6a1c4683cb2b659d0ddfb1dfe"; break;
            case 10000: expected = "c5f02d486738f71a19be2f6356c9d9e44afaf352b0905766736415f269bb273d"; break;
            }
        } else switch (step) {
        case 1: expected = "ad506ead26431e8dfdde8699465b454fc22c35af65c3ee83d11279e0104cc000"; break;
        case 2: expected = "77d985eaa5207a90b525fd6837e1df4750c8a2c0cb9663aa707f523b9572fda8"; break;
        case 10: expected = "ab1d17fb0b63867c371c2b2c5336c07e06afaaa46b34ed77c409ac50ec64905f"; break;
        case 10000: expected = "57c35a34f032e6a9d6f2ea26d1541a3ca4898e0902fe1943c4a284de214970bb"; break;
        }
        if (expected) {
            std::vector<unsigned char> bytes(count * sizeof(float));
            std::memcpy(bytes.data(), next.data(), bytes.size());
            if (oni::native::sha256(bytes) != expected)
                throw std::runtime_error("external conduction mismatch at step " + std::to_string(step));
        }
    }
    std::cout << "ordered_region steps=10000 external_checkpoints=4 peak_relative_drift=" << peak << '\n';
    return candidates;
}

void transition_scan(double limit, bool strict) {
    using namespace oni_flux;
    // More than one block of hits, then a nonempty rectangle without hits,
    // an empty rectangle and a clipped subset. No contact can change a tie.
    std::vector<ConductionCell> cells(31 * 17, {303, 1, 0, 0});
    TransitionProbe probe;
    probe.element_count = 2;
    probe.rules.resize(cells.size(), {300, 300, 0, 1, true});
    for (std::size_t i = 0; i < cells.size(); ++i)
        cells[i].temperature = i % 2 ? 304 : 296;
    cells[0].temperature = 303;
    cells[1].temperature = 297;
    probe.rules[2].occupied = false;
    probe.rules[3].higher = 2;
    const ConductionRegion regions[] = {{0, 0, 31, 17}, {0, 0, 4, 1}, {3, 2, 3, 5}, {2, 1, 5, 3}};
    if (run_ordered(31, cells, limit, strict, false, regions, 2, probe) != 1058)
        throw std::runtime_error("unexpected transition hit count");
}

// Run each writer in isolation so duplicate stores cannot hide behind equal values.
void check_contact_ownership() {
    using namespace oni_flux;
    constexpr ContactPair pairs[] = {{1, 0, 0, 0}, {2, 0, 0, 0}, {3, 0, 0, 0}, {4, 0, 0, 0}}; // Deliberately asymmetric to check index order.
    constexpr TransitionRule table[] = {{0, 300, 0xffff, 1, true}, {300, 0, 0, 0xffff, true}};
    for (unsigned mask = 0; mask < 512; ++mask) {
        ResidentMaterial materials[9]{};
        std::uint32_t marks[9]{};
        unsigned right[9]{}, above[9]{};
        for (unsigned i = 0; i < 9; ++i) {
            materials[i] = {1, static_cast<std::uint16_t>(i % 2)};
            marks[i] = mask & (1u << i) ? 7 : 6;
        }
        for (unsigned i = 0; i < 9; ++i) {
            if (marks[i] != 7) continue;
            ConductionCell cells[9]{};
            TransitionRule rules[9]{};
            for (auto& c : cells) c = {300, 1, -1, -1};
            rebuild_hit_contacts(cells, materials, rules, table, pairs, 2, 3, 9, i, marks, 7);
            for (unsigned j = 0; j < 9; ++j) {
                if (rules[j].occupied != (j == i)) throw std::runtime_error("wrong rule owner");
                if (cells[j].right != -1) {
                    ++right[j];
                    if (cells[j].right != (j % 3 == 2 ? 0 : pairs[1 + j % 2].bare))
                        throw std::runtime_error("wrong horizontal contact");
                }
                if (cells[j].above != -1) {
                    ++above[j];
                    if (cells[j].above != (j >= 6 ? 0 : pairs[1 + j % 2].bare))
                        throw std::runtime_error("wrong vertical contact");
                }
            }
        }
        for (unsigned i = 0; i < 9; ++i) {
            const bool x = marks[i] == 7 || (i % 3 != 2 && marks[i + 1] == 7);
            const bool y = marks[i] == 7 || (i < 6 && marks[i + 3] == 7);
            if (right[i] != x || above[i] != y) throw std::runtime_error("missing or duplicate contact");
        }
    }
}

void check_batch_faults() {
    using namespace oni_flux;
    const ResidentMaterial sample{1, 0};
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    if (batch_fault(0, 0, {-0.f, FLT_MAX, 0, 1}, sample) != no_fault ||
        batch_fault(0, 0, {nan, -1, 0, 0}, sample) != 0 ||
        batch_fault(0, 0, {0, inf, 0, 0}, sample) != 1 ||
        batch_fault(0, 0, {0, 0, -1, nan}, sample) != 2 ||
        batch_fault(0, 0, {0, 0, 0, -inf}, sample) != 3 ||
        batch_fault(0, 0, {}, {-1, 0}) != 4 ||
        batch_fault(max_checked_slots, UINT32_MAX, {}, {-1, 0}) != no_fault - 3)
        throw std::runtime_error("batch fault encoding");

    // Two cells overflow in one region, a lower index overflows later.
    // Slot 1 is empty and must still count toward the diagnostic position.
    const ConductionRegion schedule[] = {{}, {1, 0, 3, 1}, {0, 0, 1, 1}};
    const TransitionRule table[] = {{0, 300, 0xffff, 1, true, true},
                                    {0, 0, 0xffff, 0xffff, true, true}};
    const float cp[] = {1, FLT_MAX};
    ResidentMaterial materials[] = {{2, 0}, {2, 0}, {2, 0}};
    ConductionCell cells[] = {{310, 2, 0, 0}, {310, 2, 0, 0}, {310, 2, 0, 0}};
    constexpr auto expected = "batch slot=2 cell=(1,0) field=capacity";
    try {
#ifdef ONI_TEST_CUDA
        const ContactPair pairs[4]{};
        const TransitionRule rules[] = {table[0], table[0], table[0]};
        CudaConduction device(3, cells, rules, 2, materials, cp, pairs, table);
        device.advance_local_checked(schedule);
#else
        FaultKey first = no_fault;
        std::uint32_t marks[3]{};
        unsigned slot = 0;
        for (const auto r : schedule) {
            ++slot;
            ConductionCell out[3]{};
            for (unsigned i = 3; i-- > 0;) {
                conduct_local_cell(cells, out, materials, cp, table, 2, 3, r, i, marks, slot);
                first = std::min(first, batch_fault(slot, i, out[i], materials[i]));
            }
            std::copy_n(out, 3, cells);
        }
        check_batch_result(first, 3);
#endif
    } catch (const std::runtime_error& error) {
        if (std::string_view(error.what()) != expected) throw;
        std::cout << "expected_fault " << expected << '\n';
        return;
    }
    throw std::runtime_error("missed batch capacity overflow");
}

#ifndef ONI_TEST_CUDA
void check_host_energy(std::span<const oni_flux::ConductionCell> cells,
                       oni_flux::EnergyTarget target, std::size_t slot) {
    using namespace oni_flux;
    double sums[energy_lanes];
    for (unsigned lane = 0; lane < energy_lanes; ++lane)
        sums[lane] = lane_energy(cells.data(), cells.size(), lane);
    for (unsigned stride = energy_lanes / 2; stride; stride /= 2)
        for (unsigned lane = 0; lane < stride; ++lane)
            sums[lane] += sums[lane + stride];
    check_batch_result(energy_fault(target, slot, sums[0]), 1);
}
#endif

void check_transient_events() {
    using namespace oni_flux;
    // Deliberately overlapping thresholds: the second change undoes the first.
    const TransitionRule table[] = {{0, 300, 0xffff, 1, true, true},
                                    {310, 0, 0, 0xffff, true, true}};
    const float cp[] = {1, 1};
    const ConductionRegion schedule[] = {{}, {0, 0, 1, 1}, {0, 0, 1, 1}};
    const BatchEvent expected[] = {{2, 0, {Transition::heating, 1}}, {3, 0, {Transition::cooling, 0}}};
    validate_events(expected, schedule, 1, 1, 2);
    const BatchEvent duplicate[] = {expected[0], expected[0]};
    try {
        validate_events(duplicate, schedule, 1, 1, 2);
        throw std::runtime_error("duplicate reference accepted");
    } catch (const std::invalid_argument&) {}
    if ((event_fault(2, 0, {}, expected, 2) & 7) != 5 ||
        (event_fault(2, 0, {Transition::heating, 0}, expected, 2) & 7) != 6)
        throw std::runtime_error("missed missing or retargeted transition");

    ConductionCell cell{305, 1, 0, 0};
    ResidentMaterial material{1, 0};
    FaultKey first = no_fault;
    std::uint32_t mark = 0;
    float intermediate = 0;
    for (unsigned slot = 2; slot <= 3; ++slot) {
        const auto old = cell;
        const auto choice = conduct_local_cell(&old, &cell, &material, cp, table, 2, 1,
                                                schedule[slot - 1], 0, &mark, slot);
        if (event_fault(slot, 0, choice, expected, 2) != no_fault)
            throw std::runtime_error("wrong transient trajectory");
        if (slot == 2) intermediate = cell.temperature;
        first = std::min(first, event_fault(slot, 0, choice, nullptr, 0));
    }
    if (cell.temperature != 305 || material.element != 0 || cell.capacity != 1)
        throw std::runtime_error("transient fixture did not reconverge");
    // The final total is correct. Only the second target is deliberately wrong.
    const EnergyTarget energy[] = {{305, 0}, {304, 0}, {305, 0}};
    validate_energy(energy, std::size(schedule));
    try {
        validate_energy(energy, 2);
        throw std::runtime_error("wrong energy target count accepted");
    } catch (const std::invalid_argument&) {}
    if (energy_fault({1, 0.5}, 1, 1.5) != no_fault ||
        energy_fault({1, 0}, max_checked_slots, 2) == no_fault ||
        energy_fault({1, 0}, 1, std::numeric_limits<double>::quiet_NaN()) == no_fault)
        throw std::runtime_error("energy fault boundary");
    try {
#ifdef ONI_TEST_CUDA
        const ContactPair pairs[4]{};
        CudaConduction device(1, {&cell, 1}, {table, 1}, 2, {&material, 1}, cp, pairs, table);
        device.compare_local_events(schedule, expected, std::nullopt, energy);
#else
        const ConductionCell mid{intermediate, 1, 0, 0};
        check_host_energy({&mid, 1}, energy[1], 2);
#endif
        throw std::runtime_error("missed transient energy error");
    } catch (const std::runtime_error& error) {
        if (std::string_view(error.what()) != "batch slot=2 field=energy_residual") throw;
        std::cout << "expected_energy " << error.what() << '\n';
    }
    // One ULP of injected error only at the intermediate temperature.
    const float samples[] = {std::nextafter(303.5f, 304.f), 305};
    const double gap = double(samples[0]) - 303.5;
    const auto r = schedule[1];
    const float zero = 0;
    if (temperature_fault({samples, false, gap}, r, 2, 1, 0, intermediate) != no_fault ||
        temperature_fault({samples, false, gap / 2}, r, 2, 1, 0, intermediate) == no_fault ||
        temperature_fault({&zero, true, 0}, r, 2, 1, 0, -0.f) == no_fault ||
        temperature_fault({&zero, false, 0}, r, 2, 1, 0, -0.f) != no_fault)
        throw std::runtime_error("temperature comparison boundary");
    try {
        validate_temperatures({{samples, 1}, true, 0}, schedule, 1, 1);
        throw std::runtime_error("short trace accepted");
    } catch (const std::invalid_argument&) {}
    try {
#ifdef ONI_TEST_CUDA
        const ContactPair pairs[4]{};
        CudaConduction device(1, {&cell, 1}, {table, 1}, 2, {&material, 1}, cp, pairs, table);
        device.compare_local_events(schedule, expected, TemperatureTrace{samples, true, 0});
#else
        check_batch_result(temperature_fault({samples, true, 0}, r, 2, 1, 0, intermediate), 1);
#endif
        throw std::runtime_error("missed transient temperature error");
    } catch (const std::runtime_error& error) {
        if (std::string_view(error.what()) != "batch slot=2 cell=(0,0) field=temperature_delta") throw;
        std::cout << "expected_drift " << error.what() << '\n';
    }
    try {
#ifdef ONI_TEST_CUDA
        const ContactPair pairs[4]{};
        CudaConduction device(1, {&cell, 1}, {table, 1}, 2, {&material, 1}, cp, pairs, table);
        device.compare_local_events(schedule, {});
#else
        check_batch_result(first, 1);
#endif
    } catch (const std::runtime_error& error) {
        if (std::string_view(error.what()) != "batch slot=2 cell=(0,0) field=transition_branch") throw;
        std::cout << "expected_divergence " << error.what() << '\n';
        return;
    }
    throw std::runtime_error("missed transient event");
}

void check_insulation() {
    using namespace oni_flux;
    ContactMaterial a{1.37f, {1, 0.73f, 1}, 3, 0};
    ContactMaterial b{4.29f, {1, 1, 1.18f}, 2, 0};
    const ContactPair pairs[] = {{}, make_contact_pair(a, b), make_contact_pair(b, a), {}};
    for (unsigned x = 0; x < 256; ++x) {
        for (unsigned y = 0; y < 256; ++y) {
            a.insulation = static_cast<std::uint8_t>(x);
            b.insulation = static_cast<std::uint8_t>(y);
            const ResidentMaterial left{1, 0, a.insulation}, right{1, 1, b.insulation};
            const auto bits = [](float f) { return std::bit_cast<std::uint32_t>(f); };
            const auto expected = bits(detail::contact_factor(a, b));
            if (bits(resident_contact(pairs, 2, left, right)) != expected ||
                bits(resident_contact(pairs, 2, right, left)) != expected)
                throw std::runtime_error("insulation mismatch " + std::to_string(x) + "," + std::to_string(y));
        }
    }
}

// The fixed coupled fixtures use a cumulative 1e-7 relative energy budget.
// Compare both backends to the same CPU sources, including phase adjustments.
struct CoupledEnergy {
    static long double total(std::span<const oni_flux::ConductionCell> cells) {
        long double sum = 0;
        for (const auto& cell : cells)
            sum += static_cast<long double>(cell.capacity) * cell.temperature;
        return sum;
    }

    long double initial, sources = 0, peak = 0;
    std::size_t peak_slot = 0;

    void advance(const oni_flux::PhaseBalance& balance) {
        sources += balance.net_energy_input();
    }

    void check(std::span<const oni_flux::ConductionCell> cells, std::size_t slot,
               std::string_view path) {
        const auto residual = (total(cells) - initial) - sources;
        const auto error = std::abs(residual) / (initial > 0 ? initial : 1);
        if (!std::isfinite(error) || error > 1e-7L) {
            throw std::runtime_error(std::string(path) + " slot=" + std::to_string(slot)
                                     + " field=energy_residual");
        }
        if (error > peak) {
            peak = error;
            peak_slot = slot;
        }
    }
};

void check_coupled_sources() {
    using namespace oni_flux;
    const PhaseMaterial table[] = {
        {2, {}, 0, 300, 0xffff, 1, false, true},
        {4, {}, 0, 0, 0xffff, 0xffff, false, false}
    };
    PhaseCell state[] = {{1, 0, 255, false}, {1, 0, 255, false}};
    ConductionCell cells[] = {{0.5f, 2, 0, 0}, {10001, 2, 0, 0}};
    CoupledEnergy ledger{CoupledEnergy::total(cells)};
    const auto balance = advance_phase_region(2, {0, 0, 2, 1}, table, state, cells);
    if (balance.clamps.added != 1 || balance.clamps.removed != 2 ||
        balance.capacity_delta_energy != 20000 || balance.temperature_delta_energy != -6)
        throw std::runtime_error("wrong clamp or phase energy");
    ledger.advance(balance);
    ledger.check(cells, 1, "fixture");
    if (ledger.peak != 0) throw std::runtime_error("inexact source accounting");
    cells[0].temperature += 1;
    try {
        ledger.check(cells, 2, "fixture");
    } catch (const std::runtime_error& e) {
        if (std::string_view(e.what()) != "fixture slot=2 field=energy_residual") throw;
        std::cout << "expected_fault " << e.what() << '\n';
        return;
    }
    throw std::runtime_error("missed injected energy error");
}

void coupled_candidate(double limit, bool strict, bool lookup, bool insulated = false) {
    using namespace oni_flux;
    const auto rejects = [](std::size_t first, std::size_t second) {
        const ConductionPatch invalid[] = {{first, 0, 0, {}}, {second, 0, 0, {}}};
        try {
            validate_patches(invalid, 2);
        } catch (const std::invalid_argument&) {
            return true;
        }
        return false;
    };
    if (!rejects(0, 0) || !rejects(1, 0) || !rejects(1, 2))
        throw std::runtime_error("unsafe patch indices accepted");
    const PhaseMaterial table[] = {
        {2, {1, {1, 1, 1}, 3, 255}, 0, 300, 0xffff, 1, false, true},
        {4, {4, {1, 1, 1}, 2, 255}, 300, 0, 0, 0xffff, true, false}
    };
    constexpr std::size_t width = 31, count = width * 17;
    constexpr ConductionRegion regions[] = {
        {1, 0, 21, 12}, {10, 3, 31, 17}, {0, 4, 17, 16}, {3, 2, 4, 3}
    };
    std::vector<PhaseCell> state(count);
    std::vector<ConductionCell> cpu(count);
    for (std::size_t i = 0; i < count; ++i) {
        state[i] = {(i % 13) * 0.25f, static_cast<std::uint16_t>(i % 2), 255, false};
        if (insulated) state[i].insulation = static_cast<std::uint8_t>(i * 71);
        cpu[i].temperature = 240 + (i * 71 % 1200) / 10.f;
    }
    // Build the initial contacts without advancing any cell.
    advance_phase_region(width, {}, table, state, cpu);
    auto candidate = cpu;
    auto materials = state;
    std::vector<ResidentMaterial> resident;
    for (auto cell : state) resident.push_back({cell.mass, cell.element, cell.insulation, cell.notify_melt});
    const float specific_heat[] = {table[0].specific_heat, table[1].specific_heat};
    const auto make_rule = [&](PhaseCell cell) {
        const auto& m = table[cell.element];
        return TransitionRule{m.low, m.high, m.lower, m.higher, cell.mass > 0};
    };
    std::vector<TransitionRule> rules(count);
    std::transform(materials.begin(), materials.end(), rules.begin(), make_rule);
    // A threshold-only edit must survive even with identical thermal fields.
    auto updated = rules;
    updated[1].low += 1;
    const auto test = conduction_patches(cpu, cpu, rules, updated);
    if (test.size() != 1 || test.front().index != 1 || test.front().rule.low != updated[1].low)
        throw std::runtime_error("missing rule-only patch");
    std::vector<ContactPair> pairs;
    std::vector<TransitionRule> by_element;
    if (lookup) {
        for (const auto& a : table) {
            const bool local = (a.lower == 0xffff || a.local_cooling) &&
                               (a.higher == 0xffff || a.local_heating);
            by_element.push_back({a.low, a.high, a.lower, a.higher, false, local});
            for (const auto& b : table)
                pairs.push_back(make_contact_pair(a.contact, b.contact));
        }
        validate_pair_table(resident, std::size(table), pairs, by_element);
    }
    auto batched = candidate;
    auto batch_materials = resident;
    if (lookup) {
        if (!can_batch_local(resident, by_element)) throw std::runtime_error("local batch rejected");
        auto unsafe = by_element;
        unsafe[0].local_only = false;
        batch_materials[0].notify_melt = true;
        if (can_batch_local(resident, unsafe) || can_batch_local(batch_materials, by_element))
            throw std::runtime_error("eventful batch accepted");
        batch_materials = resident;
        std::vector<ConductionRegion> schedule;
        for (unsigned step = 0; step < 64; ++step)
            for (auto r : regions) schedule.push_back(r);
        schedule.insert(schedule.begin() + 1, ConductionRegion{2, 0, 2, 1});
        auto oracle = cpu;
        CoupledEnergy batch_energy{CoupledEnergy::total(cpu)};
        auto oracle_state = state;
        std::vector<EnergyTarget> targets;
        std::vector<BatchEvent> trace;
        std::vector<float> samples;
        for (std::size_t slot = 1; slot <= schedule.size(); ++slot) {
            const auto balance = advance_phase_region(width, schedule[slot - 1], table, oracle_state, oracle);
            batch_energy.advance(balance);
            targets.push_back({static_cast<double>(batch_energy.initial + batch_energy.sources),
                               static_cast<double>(batch_energy.initial * 1e-7L)});
            batch_energy.check(oracle, slot, "batch_cpu");
            const auto r = schedule[slot - 1];
            for (auto y = r.y0; y < r.y1; ++y)
                for (auto x = r.x0; x < r.x1; ++x) samples.push_back(oracle[y * width + x].temperature);
            for (const auto& c : balance.changes)
                trace.push_back({static_cast<std::uint32_t>(slot), static_cast<std::uint32_t>(c.cell),
                                 {c.branch, c.target}});
        }
        validate_energy(targets, schedule.size());
        validate_events(trace, schedule, width, count, std::size(table));
        const TemperatureTrace temperatures{samples, strict, limit};
        validate_temperatures(temperatures, schedule, width, count / width);
        std::cout << "reference_temperatures=" << samples.size() << std::endl;
#ifdef ONI_TEST_CUDA
        CudaConduction queued(width, batched, rules, std::size(table), batch_materials,
                              specific_heat, pairs, by_element);
        if (insulated) queued.compare_local_events(schedule, trace, temperatures, targets);
        else queued.advance_local(schedule);
        queued.download(batched);
        queued.download_materials(batch_materials);
#else
        auto out = batched;
        auto batch_rules = rules;
        TemperatureView view{samples.data(), strict, limit};
        std::vector<std::uint32_t> stamps(count);
        std::uint32_t batch = 0;
        for (std::size_t slot = 1; slot <= schedule.size(); ++slot) {
            const auto r = schedule[slot - 1];
            if (r.x0 == r.x1 || r.y0 == r.y1) {
                if (insulated) check_host_energy(batched, targets[slot - 1], slot);
                continue;
            }
            ++batch;
            for (std::size_t i = 0; i < count; ++i) {
                const auto choice = conduct_local_cell(batched.data(), out.data(), batch_materials.data(), specific_heat,
                                   by_element.data(), std::size(table), width, r, i, stamps.data(), batch);
                check_batch_result(event_fault(slot, i, choice, trace.data(), trace.size()), width);
                check_batch_result(temperature_fault(view, r, slot, width, i, out[i].temperature), width);
            }
            for (auto y = r.y0; y < r.y1; ++y) {
                for (auto x = r.x0; x < r.x1; ++x) {
                    const auto i = y * width + x;
                    if (stamps[i] == batch)
                        rebuild_hit_contacts(out.data(), batch_materials.data(), batch_rules.data(),
                                             by_element.data(), pairs.data(), std::size(table), width,
                                             count, i, stamps.data(), batch);
                }
            }
            batched.swap(out);
            view.values += (r.x1 - r.x0) * (r.y1 - r.y0);
            if (insulated) {
                for (std::size_t i = 0; i < count; ++i)
                    check_batch_result(batch_fault(slot, i, batched[i], batch_materials[i]), width);
                check_host_energy(batched, targets[slot - 1], slot);
            }
        }
#endif
        if (insulated) std::cout << "energy_slots=" << targets.size() << std::endl;
        std::cout << "batch_cpu_peak=" << batch_energy.peak << " slot=" << batch_energy.peak_slot;
        batch_energy.check(batched, schedule.size(), "batch_final");
        std::cout << " batch_energy_checked=1 slots=" << schedule.size() << std::endl;
    }
#ifdef ONI_TEST_CUDA
    CudaConduction device(width, candidate, rules, std::size(table), resident, specific_heat, pairs, by_element);
#else
    std::vector<std::uint32_t> marks(count);
#endif
    CoupledEnergy trajectory{CoupledEnergy::total(cpu)};
    std::size_t events = 0, records = 0, uploads = 0;
    bool first_bits = true;
    TemperatureDrift drift;
    for (unsigned pass = 0; pass < 256; ++pass) {
        const auto region = regions[pass % 4];
        const auto expected = advance_phase_region(width, region, table, state, cpu);
        trajectory.advance(expected);
#ifdef ONI_TEST_CUDA
        device.advance(region);
        device.download(candidate);
#else
        const auto old = candidate;
        for (std::size_t i = 0; i < count; ++i)
            candidate[i].temperature = ordered_conduction_cell(old.data(), i, width, region);
#endif
        auto post = candidate;
        const auto observed = phase_step(width, region, table, materials, post);
        const auto report = [&](std::size_t i, const char* field) {
            std::cout << "coupled step=" << 1 + pass / 4 << " region=" << 1 + pass % 4
                      << " cell=(" << i % width << ',' << i / width << ") field=" << field;
        };
#ifdef ONI_TEST_CUDA
        auto hits = device.scan(region);
        std::sort(hits.begin(), hits.end(), [](const auto& a, const auto& b) { return a.cell < b.cell; });
#else
        std::vector<TransitionHit> hits;
        for (auto y = region.y0; y < region.y1; ++y) {
            for (auto x = region.x0; x < region.x1; ++x) {
                const auto i = y * width + x;
                const auto choice = transition_choice(rules[i], candidate[i].temperature, std::size(table));
                if (choice.branch != Transition::none)
                    hits.push_back({static_cast<std::uint32_t>(i), choice});
            }
        }
#endif
        const auto scan = std::mismatch(hits.begin(), hits.end(), observed.changes.begin(),
                                        observed.changes.end(), [](const TransitionHit& hit, const PhaseChange& c) {
            return hit.cell == c.cell && hit.choice.branch == c.branch && hit.choice.target == c.target;
        });
        if (scan.first != hits.end() || scan.second != observed.changes.end()) {
            const auto a = scan.first == hits.end() ? count : scan.first->cell;
            const auto b = scan.second == observed.changes.end() ? count : scan.second->cell;
            report(std::min(a, b), "transition_rule");
            std::cout << " event=" << scan.first - hits.begin() << '\n';
            throw std::runtime_error("resident transition rule mismatch");
        }
        const auto mismatch = std::mismatch(expected.changes.begin(), expected.changes.end(),
                                            observed.changes.begin(), observed.changes.end());
        if (mismatch.first != expected.changes.end() || mismatch.second != observed.changes.end()) {
            const auto a = mismatch.first == expected.changes.end() ? count : mismatch.first->cell;
            const auto b = mismatch.second == observed.changes.end() ? count : mismatch.second->cell;
            report(std::min(a, b), "transition");
            std::cout << " event=" << mismatch.first - expected.changes.begin() << '\n';
            throw std::runtime_error("coupled event mismatch");
        }
        events += observed.changes.size();
        std::vector<ConductionPatch> patches;
        if (!lookup) {
            std::transform(materials.begin(), materials.end(), updated.begin(), make_rule);
            patches = conduction_patches(candidate, post, rules, updated);
        }
        records += patches.size();
        uploads += !patches.empty();
#ifdef ONI_TEST_CUDA
        device.commit_local_hits(patches);
        if (!hits.empty()) {
            device.download(candidate);
            device.download_materials(resident);
        }
        for (const auto& patch : patches) rules[patch.index] = patch.rule;
#else
        validate_patches(patches, count);
        for (const auto& hit : hits) apply_local_hit(candidate.data(), resident.data(), specific_heat, hit);
        if (lookup && !hits.empty()) {
            const auto batch = pass + 1;
            for (const auto& hit : hits) marks[hit.cell] = batch;
            for (auto it = hits.rbegin(); it != hits.rend(); ++it)
                rebuild_hit_contacts(candidate.data(), resident.data(), rules.data(), by_element.data(),
                                     pairs.data(), std::size(table), width, count, it->cell, marks.data(), batch);
        }
        for (const auto& patch : patches) apply_conduction_patch(candidate.data(), rules.data(), patch);
#endif
        for (std::size_t i = 0; i < count; ++i) {
            const auto bits = [](float v) { return std::bit_cast<std::uint32_t>(v); };
            const auto& got = candidate[i];
            const auto& ref = cpu[i];
            const auto field = resident[i].element != state[i].element ? "element"
                             : bits(resident[i].mass) != bits(state[i].mass) ? "mass"
                             : bits(got.temperature) != bits(post[i].temperature) ? "phase_temperature"
                             : bits(got.capacity) != bits(ref.capacity) ? "capacity"
                             : bits(got.right) != bits(ref.right) ? "right"
                             : bits(got.above) != bits(ref.above) ? "above" : nullptr;
            if (field) {
                report(i, field);
                std::cout << '\n';
                throw std::runtime_error("coupled patch mismatch");
            }
            const bool differs = bits(got.temperature) != bits(ref.temperature);
            const bool fail = !std::isfinite(got.temperature) || got.temperature < 0 ||
                              (strict ? differs : std::abs(double(got.temperature) - ref.temperature) > limit);
            if ((first_bits && differs) || fail) {
                report(i, "temperature");
                std::cout << " cpu_bits=" << bits(ref.temperature)
                          << " candidate_bits=" << bits(got.temperature) << '\n';
                first_bits = false;
            }
            if (std::isfinite(got.temperature) && got.temperature >= 0)
                drift.observe(ref.temperature, got.temperature, pass + 1, i);
            if (fail) {
                drift.print(width);
                std::cout << '\n';
                throw std::runtime_error("coupled temperature mismatch");
            }
        }
        trajectory.check(candidate, pass + 1, "coupled");
    }
    std::cout << "coupled_energy_peak=" << trajectory.peak << " pass=" << trajectory.peak_slot
              << " net_sources=" << trajectory.sources << std::endl;
    if (lookup) {
        for (std::size_t i = 0; i < count; ++i) {
            const auto bits = [](float v) { return std::bit_cast<std::uint32_t>(v); };
            const auto& a = batched[i];
            const auto& b = candidate[i];
            const auto field = bits(a.temperature) != bits(b.temperature) ? "temperature"
                             : bits(a.capacity) != bits(b.capacity) ? "capacity"
                             : bits(a.right) != bits(b.right) ? "right"
                             : bits(a.above) != bits(b.above) ? "above"
                             : batch_materials[i].element != resident[i].element ? "element"
                             : batch_materials[i].insulation != resident[i].insulation ? "insulation"
                             : bits(batch_materials[i].mass) != bits(resident[i].mass) ? "mass" : nullptr;
            if (field) {
                std::cout << "batch_final cell=(" << i % width << ',' << i / width << ") field=" << field << '\n';
                throw std::runtime_error("queued and checked trajectories disagree");
            }
        }
        std::cout << "batch_final_bits=1 ";
    }
    if (events != (insulated ? 249 : 421) || records != (lookup ? 0 : 1022) || uploads != (lookup ? 0 : 104))
        throw std::runtime_error("missing coupled patch coverage");
    std::cout << (insulated ? "insulated_regions=256 events="
                            : lookup ? "resident_regions=256 events=" : "coupled_regions=256 events=")
              << events << " nonempty_batches=" << uploads
              << " patch_records=" << records << " payload_bytes=" << records * sizeof(ConductionPatch) << '\n';
    std::cout << "coupled_drift passes=256";
    drift.print(width);
    std::cout << '\n';
}

// SHA-256 of little-endian float temperatures from the external sweep, not
// from this gather. See docs/ordered-conduction.md for the reference boundary.
void ordered_region(double limit, bool strict) {
    using namespace oni_flux;
    constexpr std::size_t width = 31, count = width * 17;
    std::vector<ConductionCell> cells(count);
    std::uint32_t seed = 20261223;
    const auto draw = [&] { return seed = 1664525u * seed + 1013904223u; };
    for (std::size_t i = 0; i < count; ++i) {
        auto& cell = cells[i];
        cell.temperature = 250 + (draw() % 10000) / 37.f;
        cell.capacity = i % 17 == 5 ? 0.f : 1 + (draw() % 1000) / 31.f;
        cell.right = i % 19 == 0 ? 0.f : (draw() % 1000) / 49.f;
        cell.above = (draw() % 1000) / 11.f;
    }
    auto regional = cells;
    run_ordered(width, cells, limit, strict, true);
    constexpr ConductionRegion schedule[] = {
        {1, 0, 21, 12}, {10, 3, 31, 17}, {0, 4, 17, 16}, {3, 2, 4, 3}
    };
    std::cout << "region_cycle=4 ";
    run_ordered(width, regional, limit, strict, true, schedule);
}

void synthetic(std::size_t width, std::size_t height, int steps, double limit, bool strict, bool heterogeneous = false) {
    const auto size = width * height;
    Grid t(size), c(size), k(heterogeneous ? size : 0);
    for (std::size_t i = 0; i < size; ++i) {
        t[i] = 250 + (37 * i + 13) % 151;
        c[i] = i % 17 == 5 ? 0 : 1 + i % 4;
        if (heterogeneous) k[i] = i % 19 == 0 ? 0 : 1 + i % 3;
    }
    if (size == 1) t[0] = -0.0;
    compare(width, std::move(t), c, heterogeneous ? 0.0625 : 0.125, steps, limit, strict, k);
}

#ifdef ONI_HEAT_HEADER
using Material = oni_sim::Element;
static_assert(std::is_standard_layout_v<Material> && sizeof(Material) == 164);
static_assert(offsetof(Material, id) == 0);
static_assert(std::is_same_v<decltype(Material::ONI_HEAT_MEMBER), float>);
static_assert(offsetof(Material, ONI_HEAT_MEMBER) >= sizeof(std::uint32_t));
#ifdef ONI_CONDUCTIVITY_MEMBER
static_assert(std::is_same_v<decltype(Material::ONI_CONDUCTIVITY_MEMBER), float>);
static_assert(offsetof(Material, ONI_CONDUCTIVITY_MEMBER) >= sizeof(std::uint32_t));
static_assert(offsetof(Material, ONI_CONDUCTIVITY_MEMBER) != offsetof(Material, ONI_HEAT_MEMBER));
#endif

// read_frame_inputs has checked every cell index and the full table size.
void read_material(const oni::native::FrameInputs& input, const unsigned char* cell,
                   double& capacity, [[maybe_unused]] double& conductivity) {
    std::uint16_t index;
    std::memcpy(&index, cell, sizeof(index));
    const auto* element = input.files.at("elements").data() + 4 + sizeof(Material) * index;
    float value;
    std::memcpy(&value, element + offsetof(Material, ONI_HEAT_MEMBER), sizeof(value));
    oni::native::require(std::isfinite(value) && value > 0,
                         "invalid specific heat at element index " + std::to_string(index));
    capacity *= value;
#ifdef ONI_CONDUCTIVITY_MEMBER
    std::memcpy(&value, element + offsetof(Material, ONI_CONDUCTIVITY_MEMBER), sizeof(value));
    oni::native::require(std::isfinite(value) && value >= 0,
                         "invalid conductivity at element index " + std::to_string(index));
    conductivity = value;
#endif
}
#endif

void captured(const char* directory, std::string_view expected, const char* abi,
              double limit, bool strict, bool ordered, bool regional) {
    using namespace oni::native;
    if (abi) {
#ifdef ONI_HEAT_HEADER
        require(std::string_view(abi) == ONI_HEAT_SHA256, "heat ABI fingerprint mismatch");
#else
        throw std::invalid_argument("material heat not configured");
#endif
    }
#ifndef ONI_ORDERED_MATERIALS
    if (ordered) throw std::invalid_argument("ordered materials not configured");
#endif
    const auto input = read_frame_inputs(directory, true,
        regional ? FrameScope::conduction_regions : FrameScope::single);
    const auto hash = sha256({input.report.begin(), input.report.end()});
    require(hash == expected, "input check SHA-256 mismatch");
    const auto& cells = input.files.at("cells");
    std::uint32_t width, height;
    std::memcpy(&width, cells.data(), 4);
    std::memcpy(&height, cells.data() + 4, 4);
    const std::size_t size = static_cast<std::size_t>(width) * height;
#ifdef ONI_ORDERED_MATERIALS
    if (ordered) {
        static_assert(sizeof(oni_sim::Cell) == 16 && offsetof(oni_sim::Cell, insulation) == 3);
        static_assert(std::is_integral_v<decltype(Material::state)> || std::is_enum_v<decltype(Material::state)>);
        static_assert(std::is_same_v<decltype(Material::gasSurfaceAreaMultiplier), float>);
        static_assert(std::is_same_v<decltype(Material::liquidSurfaceAreaMultiplier), float>);
        static_assert(std::is_same_v<decltype(Material::solidSurfaceAreaMultiplier), float>);
        const auto& elements = input.files.at("elements");
        TransitionProbe probe;
#ifdef ONI_TRANSITION_PROBE
        static_assert(std::is_same_v<decltype(Material::lowTemp), float>);
        static_assert(std::is_same_v<decltype(Material::highTemp), float>);
        static_assert(std::is_same_v<decltype(Material::lowTempTransitionIdx), std::uint16_t>);
        static_assert(std::is_same_v<decltype(Material::highTempTransitionIdx), std::uint16_t>);
        std::memcpy(&probe.element_count, elements.data(), sizeof(probe.element_count));
        probe.rules.resize(size);
#endif
        std::vector<oni_flux::ContactMaterial> contacts(size);
        std::vector<oni_flux::ConductionCell> grid(size);
        const auto real = [](const unsigned char* p) {
            float value;
            std::memcpy(&value, p, sizeof(value));
            return value;
        };
        for (std::size_t i = 0; i < size; ++i) {
            const auto* cell = cells.data() + 14 + 16 * i;
            auto& out = grid[i];
            out.temperature = real(cell + 8);
            const float mass = real(cell + 12);
            require(mass >= 0 && out.temperature >= 0, "negative mass or temperature");
            if (mass == 0) continue;
            std::uint16_t index;
            std::memcpy(&index, cell, sizeof(index));
            const auto* record = elements.data() + 4 + sizeof(Material) * index;
#ifdef ONI_TRANSITION_PROBE
            auto& rule = probe.rules[i];
            rule.occupied = true;
            rule.low = real(record + offsetof(Material, lowTemp));
            rule.high = real(record + offsetof(Material, highTemp));
            std::memcpy(&rule.lower, record + offsetof(Material, lowTempTransitionIdx), 2);
            std::memcpy(&rule.higher, record + offsetof(Material, highTempTransitionIdx), 2);
            require((rule.lower == 0xffff || std::isfinite(rule.low)) &&
                    (rule.higher == 0xffff || std::isfinite(rule.high)), "nonfinite transition threshold");
#endif
            const float cp = real(record + offsetof(Material, ONI_HEAT_MEMBER));
            out.capacity = cp * mass;
            require(std::isfinite(out.capacity) && cp >= 0, "invalid ordered capacity");
            auto& m = contacts[i];
            m.conductivity = real(record + offsetof(Material, ONI_CONDUCTIVITY_MEMBER));
            m.phase = record[offsetof(Material, state)] & 3;
            m.insulation = cell[3];
            m.surface = {real(record + offsetof(Material, gasSurfaceAreaMultiplier)),
                         real(record + offsetof(Material, liquidSurfaceAreaMultiplier)),
                         real(record + offsetof(Material, solidSurfaceAreaMultiplier))};
        }
        oni_flux::prepare_contacts(width, grid, contacts);
        std::vector<oni_flux::ConductionRegion> regions;
        std::uint32_t substeps = 1;
        if (regional) {
            const auto& frame = input.files.at("frame");
            // This isolated experiment models a running frame with zero initial carry.
            oni_flux::SubstepClock clock;
            substeps = clock.advance(real(frame.data()));
            std::cout << "frame_mode=running carry_in=0 carry_out_bits="
                      << std::bit_cast<std::uint32_t>(clock.remainder()) << '\n';
            // Bounds are nonnegative and ordered after read_frame_inputs.
            // Clip both endpoints so padding-only regions remain empty.
            for (std::size_t offset = 0; offset < frame.size(); offset += 28) {
                std::uint32_t xy[4];
                std::memcpy(xy, frame.data() + offset + 4, sizeof(xy));
                regions.push_back({std::min(xy[0], width), std::min(xy[1], height),
                                   std::min(xy[2], width), std::min(xy[3], height)});
            }
        }
        std::cout << (regional ? "model=ordered-regions" : "model=ordered-full-grid")
                  << " input_check_sha256=" << hash
                  << " abi_sha256=" << abi << " physics_steps_verified=0\n";
        run_ordered(width, grid, limit, strict, false, regions, substeps, probe);
        return;
    }
#endif
    Grid t(size), capacity(size);
    Grid k;
#ifdef ONI_CONDUCTIVITY_MEMBER
    if (abi) k.resize(size);
#endif
    double minimum = std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i < size; ++i) {
        const auto* cell = cells.data() + 14 + i * 16;
        float temperature, mass;
        std::memcpy(&temperature, cell + 8, 4);
        std::memcpy(&mass, cell + 12, 4);
        require(temperature >= 0 && mass >= 0, "negative temperature or mass at cell " + std::to_string(i));
        t[i] = temperature;
        capacity[i] = mass;
#ifdef ONI_HEAT_HEADER
        if (abi && mass > 0) {
            double factor = 1;
            read_material(input, cell, capacity[i], factor);
            if (!k.empty()) k[i] = factor;
        }
#endif
        if (mass > 0) minimum = std::min(minimum, capacity[i]);
    }
    require(std::isfinite(minimum), "no positive heat capacity");
    // Four neighbors at most, so the sum of weights is at most one half.
    const double maximum = k.empty() ? 1 : *std::max_element(k.begin(), k.end());
    const double dt = minimum / 8 / (maximum > 0 ? maximum : 1);
    std::cout << std::setprecision(17) << "input_check_sha256=" << hash;
#ifdef ONI_HEAT_HEADER
    if (abi) {
        std::cout << " model=material-capacity abi_sha256=" << abi
                  << " specific_heat_offset=" << offsetof(Material, ONI_HEAT_MEMBER)
#ifdef ONI_CONDUCTIVITY_MEMBER
                  << " conductivity_offset=" << offsetof(Material, ONI_CONDUCTIVITY_MEMBER)
                  << " interface=harmonic"
#endif
                  << " conductance=1 model_dt=" << dt;
    } else
#endif
    {
        std::cout << " model=uniform-heat specific_heat=1 conductance=1 dt_s=" << dt;
    }
    std::cout << " physics_steps_verified=0\n";
    compare(width, std::move(t), capacity, dt, 1, limit, strict, k);
}

} // namespace

int main(int argc, char** argv) {
    try {
        const bool regional = argc > 1 && std::string_view(argv[1]) == "--region-frame";
        const bool ordered = regional || (argc > 1 && std::string_view(argv[1]) == "--ordered-frame");
        const bool material = ordered || (argc > 1 && std::string_view(argv[1]) == "--material-frame");
        const bool frame = material || (argc > 1 && std::string_view(argv[1]) == "--first-frame");
        const int required = material ? 5 : (frame ? 4 : 1);
        if (argc < required || argc > required + 1)
            throw std::invalid_argument("usage: heat comparison [--first-frame DIR HASH | "
                                        "(--material-frame|--ordered-frame|--region-frame) DIR HASH ABI_SHA256] [absolute_tolerance_K]");
        const bool strict = argc == required;
        const double limit = strict ? 0 : tolerance(argv[argc - 1]);
#ifdef ONI_TEST_CUDA
        if (!oni_flux::CudaHeat::available()) return 77;
        std::cout << "backend=cuda\n";
#else
        std::cout << "backend=host-cell\n";
#endif
        if (frame) {
            captured(argv[2], argv[3], material ? argv[4] : nullptr, limit, strict, ordered, regional);
            return 0;
        }
        synthetic(1, 1, 1, limit, strict);
        synthetic(1, 9, 32, limit, strict);
        synthetic(9, 1, 32, limit, strict);
        synthetic(31, 17, 10000, limit, strict);
        std::cout << "interface=harmonic\n";
        synthetic(31, 17, 10000, limit, strict, true);
        ordered_region(limit, strict);
        check_contact_ownership();
        check_insulation();
        check_batch_faults();
        check_threshold_drift();
        check_threshold_batch(strict, limit);
        check_coupled_sources();
        check_transient_events();
        coupled_candidate(limit, strict, false);
        coupled_candidate(limit, strict, true);
        coupled_candidate(limit, strict, true, true);
        transition_scan(limit, strict);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
