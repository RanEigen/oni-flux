#include <dlfcn.h>
#include <array>
#include <csignal>
#include <string_view>
int main(int argc, char** argv) {
    if (argc != 3) return 2;
    auto* library = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!library) return 3;
    auto initialize = reinterpret_cast<void (*)(void*)>(dlsym(library, "SIM_Initialize"));
    auto single = reinterpret_cast<void* (*)(int, int, const unsigned char*)>(dlsym(library, "SIM_HandleMessage"));
    auto batch = reinterpret_cast<void* (*)(int, int, int, const unsigned char*)>(dlsym(library, "SIM_HandleMessages"));
    if (!initialize || !single || !batch) return 4;
    const std::string_view mode = argv[2];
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
