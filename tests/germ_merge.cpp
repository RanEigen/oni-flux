#include "germ_merge.hpp"

#include <iostream>
#include <initializer_list>
#include <vector>

using namespace oni_flux;

#ifdef ONI_TEST_CUDA
int compare_cuda(const std::vector<GermCount>& cells, const std::vector<GermCount>& input,
                 const std::vector<unsigned>& offsets, const std::vector<float>& weights,
                 const std::vector<GermCount>& expected, const std::vector<unsigned>& faults);
#endif

int main() {
    const std::vector<float> weights{1, 2, 0.5f};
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
    return compare_cuda(cells, input, offsets, weights, expected, faults);
#endif
}
