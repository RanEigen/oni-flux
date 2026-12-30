#include "germ_diffusion.hpp"
#include "germ_events.hpp"
#include "germ_frame.hpp"

#include <iostream>
#include <initializer_list>
#include <vector>

using namespace oni_flux;

#ifdef ONI_TEST_CUDA
int compare_cuda(const std::vector<GermCount>& cells,
                 const std::vector<std::vector<GermEvent>>& steps,
                 const std::vector<float>& weights);
#endif

int check_stream(const std::vector<float>& weights) {
    // Match the owned synthetic frame layout, with distinct first and last cells.
    oni::native::FrameInputs frame;
    frame.complete = true;
    frame.files["visibility"].resize(6);
    auto& bytes = frame.files["cells"];
    bytes.resize(14 + 40 * 6);
    auto* records = bytes.data() + 14 + 16 * 6;
    for (unsigned i = 1; i < 5; ++i) records[i * 12] = 255;
    records[0] = 1;
    records[8] = 7;
    records[68] = 44;
    records[69] = 1;
    const auto start = initial_germs(frame, 8);
    const std::vector<std::vector<GermEvent>> steps{
        {{4, {5, 1}}, {1, {2, 0}}, {5, {1, 0}}, {4, {2, 0}}, {1, {5, 1}}},
        {},
        {{5, {2, 0}}, {0, {2, 1}}, {4, {1, 1}}, {5, {0, 1}}, {0, {-1, 1}}, {0, {3, 1}}},
        {{0, {1, 1}}, {5, {2, 0}}}
    };
    auto grid = start;

    const GermEvent invalid[] = {{0, {2, 1}}, {6, {1, 0}}};
    try {
        apply_germ_events(grid, invalid, weights);
        return 1;
    } catch (const std::out_of_range&) {
        if (grid != start) return 1;
    }
    for (std::size_t s = 0; s < steps.size(); ++s) {
        const auto faults = apply_germ_events(grid, steps[s], weights);
        const std::vector<unsigned> expected_faults = s == 2
            ? std::vector<unsigned>{5, 0, 0, 0, 0, 4} : std::vector<unsigned>(6);
        const std::vector<GermCount> expected{{s == 3 ? 8 : 7, 1}, {2, 0}, {0, 255},
                                             {0, 255}, {s >= 2 ? 24 : 23, 1}, {s == 3 ? 303 : 301, 0}};
        if (faults != expected_faults || grid != expected) {
            std::cerr << "ordered event mismatch step=" << s + 1 << '\n';
            return 1;
        }
    }
    std::cout << "ordered_steps=4 faults_step3=4,5\n";
#ifdef ONI_TEST_CUDA
    return compare_cuda(start, steps, weights);
#else
    return 0;
#endif
}
// Independent scheduling oracle: no sorting, offsets or inverse mapping.
void check_serial_order(const std::vector<float>& weights) {
    std::vector<GermCount> grid(31, {0, 255});
    auto serial = grid;
    unsigned seed = 20261230;
    const auto next = [&] { return seed = seed * 1664525u + 1013904223u; };
    for (unsigned step = 1; step <= 10000; ++step) {
        const auto before = serial;
        std::vector<unsigned> faults(grid.size());
        GermEvent events[67];
        for (unsigned i = 0; i < std::size(events); ++i) {
            const auto cell = next() % 31;
            const GermCount value{static_cast<int>(next() % 64), static_cast<std::uint8_t>(next() % 3)};
            events[i] = {cell, value};
            if (!faults[cell] && !merge_germs(serial[cell], value, weights.data(), weights.size())) {
                faults[cell] = i + 1;
                serial[cell] = before[cell];
            }
        }
        const auto actual = apply_germ_events(grid, events, weights);
        for (unsigned i = 0; i < grid.size(); ++i) {
            if (actual[i] != faults[i] || grid[i] != serial[i])
                throw std::runtime_error("serial mismatch step=" + std::to_string(step)
                                         + " cell=" + std::to_string(i));
        }
    }
    std::cout << "serial_steps=10000 events=670000\n";
}

#ifdef ONI_TEST_CUDA
int compare_diffusion_cuda(const std::vector<GermCount>&, const std::vector<GermTile>&,
                           GermRegion, std::uint8_t, unsigned);
#endif

int check_diffusion() {
    // One anchor, two outgoing halo cells. Both edges see the original 80.
    const GermRegion one{2, 0, 0, 1, 1};
    GermCount pair[] = {{80, 0}, {0, 255}, {0, 255}, {0, 255}};
    GermTile map[] = {{1, 1}, {0, 129}, {0, 1}, {0, 1}};
    validate_diffusion(pair, map, one, 0);
    const GermCount expected[] = {{60, 0}, {10, 0}, {10, 0}, {0, 255}};
    for (unsigned i = 0; i < 4; ++i)
        if (diffuse_counter(pair, map, one, i, 0) != expected[i]) return 1;
    map[1].state = 2;
    if (diffuse_counter(pair, map, one, 0, 0).count != 70 ||
        diffuse_counter(pair, map, one, 1, 0).count != 0) return 1;
    try {
        validate_diffusion(pair, map, {2, 0, 0, 2, 1}, 0);
        return 1;
    } catch (const std::invalid_argument&) {}
    pair[3] = {3, 1};
    try {
        validate_diffusion(pair, map, one, 0);
        return 1;
    } catch (const std::invalid_argument&) {}
    const GermRegion region{31, 1, 1, 30, 16};
    std::vector<GermCount> grid(31 * 17);
    std::vector<GermTile> tiles(grid.size());
    for (unsigned i = 0; i < grid.size(); ++i) {
        const int count = i % 5 ? (i * 7919) % 100003 : 0;
        grid[i] = {count, static_cast<std::uint8_t>(count ? 0 : 255)};
        tiles[i] = {static_cast<float>(i % 11) / 10, static_cast<std::uint8_t>(i % 7 ? 129 : 2)};
    }
    validate_diffusion(grid, tiles, region, 0);
    const auto initial = grid;
    const auto total = [](const auto& cells) {
        std::int64_t sum = 0;
        for (auto c : cells) sum += c.count;
        return sum;
    };
    const auto conserved = total(grid);
    auto output = grid;
    std::uint64_t digest = 0;
    constexpr unsigned steps = 1000;
    for (unsigned step = 0; step < steps; ++step) {
        for (unsigned i = 0; i < grid.size(); ++i) {
            const auto c = diffuse_counter(grid.data(), tiles.data(), region, i, 0);
            if (c.count < 0 || c.id != (c.count ? 0 : 255)) return 1;
            output[i] = c;
            digest = digest * 1000003 + c.count * 256ULL + c.id;
        }
        grid.swap(output);
        if (total(grid) != conserved) return 1;
    }
    if (digest != 17516835266724881840ULL || conserved != 20909455) return 1;
    std::cout << "diffusion_steps=" << steps << " digest=" << digest << " total=" << conserved << '\n';
#ifdef ONI_TEST_CUDA
    return compare_diffusion_cuda(initial, tiles, region, 0, steps);
#else
    return 0;
#endif
}

#ifdef ONI_TEST_CUDA
int compare_mixed_cuda(const std::vector<GermCount>&, const std::vector<GermTile>&, GermRegion,
                       const std::vector<float>&, const std::vector<GermCount>&);
#endif

int check_mixed() {
    const GermRegion r{31, 1, 1, 30, 16};
    const std::vector<float> weights{1, 2, 0.5f};
    std::vector<GermCount> grid(31 * 17, {0, 255});
    std::vector<GermTile> tiles(grid.size(), {1, 1});
    // Disjoint crosses. The centre sees all four sources in sweep order.
    for (unsigned y = 2; y <= 14; y += 4) {
        for (unsigned x = 2; x <= 28; x += 4) {
            const unsigned c = y * r.width + x;
            grid[c - r.width] = {16, 0};
            grid[c - 1] = {40, 1};
            grid[c + 1] = {24, 2};
            grid[c + r.width] = {32, 1};
            if (y > 2) tiles[c + 1].scale = 0.5f;
            if (x > 2) tiles[c - 1].state = 2;
        }
    }
    // Equal claims on a horizontal edge. The right cell donates.
    grid[15 * 31 + 29] = {32, 0};
    grid[15 * 31 + 30] = {16, 1};
    validate_mixed(grid, tiles, r, weights);
    auto out = grid;
    std::uint64_t digest = 0;
    for (unsigned i = 0; i < grid.size(); ++i) {
        const auto fault = diffuse_mixed(grid.data(), tiles.data(), r, weights.data(), weights.size(), i, out[i]);
        if (fault) {
            std::cerr << "mixed cell=" << i << " direction=" << fault << '\n';
            return 1;
        }
        digest = digest * 1000003 + out[i].count * 256ULL + out[i].id;
    }
    // Frozen against the pinned external pair sweep. Collision merges can
    // change total count, so compare both fields rather than assuming conservation.
    if (digest != 11805624773463874327ULL || out[64] != GermCount{4, 1} ||
        out[494] != GermCount{138, 0} || out[495] != GermCount{14, 1}) return 1;

    auto changed = grid;
    changed[64] = {8, 1};
    changed[33] = {192, 2};
    changed[63] = {0, 255};
    GermCount signed_debit{13, 2};
    if (!merge_germs_signed(signed_debit, {-1, 1}, weights.data(), weights.size()) ||
        signed_debit != GermCount{41, 1}) return 1;
    GermCount same_type_debit{13, 2};
    if (!merge_germs_signed(same_type_debit, {-3, 2}, weights.data(), weights.size()) ||
        same_type_debit != GermCount{10, 2}) return 1;
    auto resolved = changed[64];
    const auto direction = diffuse_mixed(changed.data(), tiles.data(), r, weights.data(),
                                         weights.size(), 64, resolved);
    if (direction != 0 || resolved != GermCount{4, 1}) {
        std::cerr << "signed cross-type debit mismatch direction=" << direction
                  << " count=" << resolved.count << " id=" << +resolved.id << '\\n';
        return 1;
    }
    std::cout << "mixed_cells=" << grid.size() << " digest=" << digest << '\n';
#ifdef ONI_TEST_CUDA
    return compare_mixed_cuda(grid, tiles, r, weights, out);
#else
    return 0;
#endif
}

int main() {
    const std::vector<float> weights{1, 2, 0.5f};
    check_serial_order(weights);
    if (const int status = check_stream(weights)) return status;
    if (const int status = check_diffusion()) return status;
    if (const int status = check_mixed()) return status;
    std::vector<GermCount> cells, input, expected;
    std::vector<unsigned> offsets{0}, faults;
    const auto add = [&](GermCount start, std::initializer_list<GermCount> events,
                         GermCount result, unsigned failure = 0) {
        cells.push_back(start);
        expected.push_back(result);
        faults.push_back(failure ? offsets.back() + failure : 0);
        input.insert(input.end(), events);
        offsets.push_back(static_cast<unsigned>(input.size()));
    };
    add({0, 255}, {{2, 0}, {5, 1}}, {2, 0});
    add({0, 255}, {{5, 1}, {2, 0}}, {23, 1});
    add({1, 0}, {{1, 0}, {0, 1}}, {1, 0}, 2);
    add({INT32_MAX, 1}, {{1, 1}}, {INT32_MAX, 1}, 1);
    add({100000, 0}, {{1, 2}}, {100000, 0}, 1);
    add({2, 1}, {{1, 3}}, {2, 1}, 1);
    add({7, 1}, {}, {7, 1});
    add({2, 1}, {{4, 0}}, {2, 1});
    add({3, 1}, {{4, 0}}, {0, 0});
    add({3, 1}, {{5, 0}}, {1, 0});
    add({4, 2}, {{0, 255}}, {4, 2});
    // Include nonintegral quotients and a partial final CUDA block.
    std::uint64_t digest = 0;
    for (unsigned a = 0; a < 3; ++a)
        for (unsigned b = 0; b < 3; ++b)
            for (int x = 1; x <= 127; ++x)
                for (int y = 1; y <= 63; ++y) {
                    GermCount r{x, static_cast<std::uint8_t>(a)};
                    const GermCount event{y, static_cast<std::uint8_t>(b)};
                    const auto start = r;
                    if (!merge_germs(r, event, weights.data(), weights.size())) return 1;
                    digest = digest * 1000003 + r.count * 256ULL + r.id;
                    add(start, {event}, r);
                }
    // Frozen from the pinned external merge function, see docs/germ-merge.md.
    if (digest != 1142484878024370875ULL) {
        std::cerr << "game counter sweep mismatch: " << digest << std::endl;
        return 1;
    }
    std::cout << "sweep=" << digest << " cells=" << cells.size() << '\n';
    for (unsigned i = 0; i < cells.size(); ++i) {
        auto result = cells[i];
        const auto fault = merge_germ_range(result, input.data(), offsets[i], offsets[i + 1],
                                            weights.data(), weights.size());
        if (fault != faults[i] || result != expected[i]) {
            std::cerr << "host cell=" << i << " count=" << result.count << " id=" << +result.id << '\n';
            return 1;
        }
    }
#ifdef ONI_TEST_CUDA
    std::vector<std::vector<GermEvent>> steps(1);
    for (unsigned i = 0; i < cells.size(); ++i)
        for (unsigned j = offsets[i]; j < offsets[i + 1]; ++j)
            steps.front().push_back({i, input[j]});
    return compare_cuda(cells, steps, weights);
#endif
}
