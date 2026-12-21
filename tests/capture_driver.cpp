#include <dlfcn.h>
#include <array>
#include <csignal>
#include <string_view>
#include <vector>
#include <cstring>
#include <limits>
#include <cstdint>
int main(int argc, char** argv) {
    if (argc != 3) return 2;
    auto* library = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!library) return 3;
    auto initialize = reinterpret_cast<void (*)(void*)>(dlsym(library, "SIM_Initialize"));
    auto single = reinterpret_cast<void* (*)(int, int, const unsigned char*)>(dlsym(library, "SIM_HandleMessage"));
    auto batch = reinterpret_cast<void* (*)(int, int, int, const unsigned char*)>(dlsym(library, "SIM_HandleMessages"));
    if (!initialize || !single || !batch) return 4;
    const std::string_view mode = argv[2];
    if (mode.starts_with("frame_")) {
        std::vector<unsigned char> elements(168), diseases(4), cells(174), frame(28), visibility(4);
        const auto put = [](auto& data, std::size_t offset, const auto& value) {
            std::memcpy(data.data() + offset, &value, sizeof(value));
        };
        put(elements, 0, std::uint32_t{1});
        put(elements, 4, std::uint32_t{42});
        put(cells, 0, std::uint32_t{2}); put(cells, 4, std::uint32_t{2});
        put(cells, 8, std::uint32_t{123}); cells[13] = 1;
        for (int i = 0; i < 4; ++i) {
            put(cells, 14 + i * 16 + 8, 300.0f);
            put(cells, 14 + i * 16 + 12, 1.0f);
            cells[14 + 4 * 16 + i * 12] = 255;
        }
        if (mode == "frame_nan") put(cells, 22, std::numeric_limits<float>::quiet_NaN());
        if (mode == "frame_truncated") cells.resize(14);
        if (mode == "frame_bad_visibility") visibility.resize(3);
        put(frame, 0, mode == "frame_zero_time" ? 0.0f : 0.2f);
        put(frame, 12, std::int32_t{2}); put(frame, 16, std::int32_t{2});
        const std::array<unsigned char, 4> start{};
        initialize(nullptr);
        single(1108437482, elements.size(), elements.data());
        single(825301935, diseases.size(), diseases.data());
        if (mode == "frame_unknown") single(123, 4, start.data());
        if (mode == "frame_reinitialize") initialize(nullptr);
        if (mode.starts_with("frame_order")) single(-931446686, 4, start.data());
        single(2062421945, cells.size(), cells.data());
        single(-931446686, 4, start.data());
        single(-775326397, frame.size(), frame.data());
        if (mode != "frame_missing") single(1078620451, visibility.size(), visibility.data());
        dlclose(library);
        return 0;
    }
    constexpr std::array<unsigned char, 8> elements{1, 0, 0, 0, 42, 0, 127, 255};
    constexpr std::array<unsigned char, 6> diseases{1, 0, 0, 0, 13, 255};
    initialize(nullptr);
    // Non-whitelisted payload must not become a table, even when its bytes match.
    single(123, elements.size(), elements.data());
    single(1108437482, mode == "invalid" ? -1 : elements.size(), elements.data());
    if (mode == "crash") std::raise(SIGSEGV);
    if (mode == "reinitialize") initialize(nullptr);
    if (mode != "incomplete") batch(825301935, diseases.size(), 1, diseases.data());
    // A duplicate table must not overwrite the first captured input.
    single(1108437482, diseases.size(), diseases.data());
    dlclose(library);
}
