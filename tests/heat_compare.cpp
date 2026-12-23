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

void captured(const char* directory, std::string_view expected, const char* abi, double limit, bool strict) {
    using namespace oni::native;
    if (abi) {
#ifdef ONI_HEAT_HEADER
        require(std::string_view(abi) == ONI_HEAT_SHA256, "heat ABI fingerprint mismatch");
#else
        throw std::invalid_argument("material heat not configured");
#endif
    }
    const auto input = read_frame_inputs(directory, true);
    const auto hash = sha256({input.report.begin(), input.report.end()});
    require(hash == expected, "input check SHA-256 mismatch");
    const auto& cells = input.files.at("cells");
    std::uint32_t width, height;
    std::memcpy(&width, cells.data(), 4);
    std::memcpy(&height, cells.data() + 4, 4);
    const std::size_t size = static_cast<std::size_t>(width) * height;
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
        const bool material = argc > 1 && std::string_view(argv[1]) == "--material-frame";
        const bool frame = material || (argc > 1 && std::string_view(argv[1]) == "--first-frame");
        const int required = material ? 5 : (frame ? 4 : 1);
        if (argc < required || argc > required + 1)
            throw std::invalid_argument("usage: heat comparison [--first-frame DIR HASH | "
                                        "--material-frame DIR HASH ABI_SHA256] [absolute_tolerance_K]");
        const bool strict = argc == required;
        const double limit = strict ? 0 : tolerance(argv[argc - 1]);
#ifdef ONI_TEST_CUDA
        if (!oni_flux::CudaHeat::available()) return 77;
        std::cout << "backend=cuda\n";
#else
        std::cout << "backend=host-cell\n";
#endif
        if (frame) {
            captured(argv[2], argv[3], material ? argv[4] : nullptr, limit, strict);
            return 0;
        }
        synthetic(1, 1, 1, limit, strict);
        synthetic(1, 9, 32, limit, strict);
        synthetic(9, 1, 32, limit, strict);
        synthetic(31, 17, 10000, limit, strict);
        std::cout << "interface=harmonic\n";
        synthetic(31, 17, 10000, limit, strict, true);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
