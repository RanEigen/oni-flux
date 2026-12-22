#include "heat_step.hpp"
#ifdef ONI_TEST_CUDA
#include "cuda_heat.hpp"
#else
#include "heat_cell.hpp"
#endif

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <iostream>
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

void compare(std::size_t width, std::size_t height, int steps, double limit, bool strict) {
    const auto size = width * height;
    Grid t(size), c(size);
    for (std::size_t i = 0; i < size; ++i) {
        t[i] = 250 + (37 * i + 13) % 151;
        c[i] = i % 17 == 5 ? 0 : 1 + i % 4;
    }
    if (size == 1) t[0] = -0.0;
    const auto initial = energy(t, c);
    constexpr double g = 1, dt = 0.125;
    Grid candidate = t;
#ifdef ONI_TEST_CUDA
    oni_flux::CudaHeat device(width, t, c, g, dt);
#else
    Grid next(size);
#endif
    double max_error = 0;
    long double peak_drift = 0;
    bool identical = true;
    for (int step = 1; step <= steps; ++step) {
        t = oni_flux::heat_step(width, t, c, g, dt);
#ifdef ONI_TEST_CUDA
        device.advance();
        device.download(candidate);
#else
        for (std::size_t i = 0; i < size; ++i)
            next[i] = oni_flux::detail::heat_cell(i, width, size, candidate.data(), c.data(), g * dt);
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
              << " max_error_K=" << max_error << " max_relative_energy_drift=" << peak_drift << '\n';
}

} // namespace

int main(int argc, char** argv) {
    try {
        if (argc > 2) throw std::invalid_argument("usage: heat comparison [absolute_tolerance_K]");
        const double limit = argc == 2 ? tolerance(argv[1]) : 0;
#ifdef ONI_TEST_CUDA
        if (!oni_flux::CudaHeat::available()) return 77;
        std::cout << "backend=cuda\n";
#else
        std::cout << "backend=host-cell\n";
#endif
        compare(1, 1, 1, limit, argc == 1);
        compare(1, 9, 32, limit, argc == 1);
        compare(9, 1, 32, limit, argc == 1);
        compare(31, 17, 10000, limit, argc == 1);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
