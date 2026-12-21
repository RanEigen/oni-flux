// Test-only C ABI fixture. Never represents the original game's behavior.
#include <array>
#include <cstdlib>
#include <cstring>

namespace {
int state = 0;
int published = 0;
void require(bool value) { if (!value) std::abort(); }
}
extern "C" {
void SIM_Initialize(void (*callback)(int, void*)) {
    require(state == 0 && callback != nullptr);
    state = 1;
#ifdef FIXTURE_callback
    callback(0, nullptr);
#endif
}
void SIM_Shutdown() {
    require(state == 1 || state == 2);
    state = 3;
}
#ifndef FIXTURE_missing
void* SIM_HandleMessages(int id, int stride, int count, const unsigned char* data) {
    require(state == 1 && id == 1092408308 && stride == 10 && count == 1 && data != nullptr);
    int width = 0, height = 0;
    std::memcpy(&width, data, 4);
    std::memcpy(&height, data + 4, 4);
    require(width == 4 && height == 4 && data[8] == 0 && data[9] == 0);
    state = 2;
#ifdef FIXTURE_null
    return nullptr;
#else
    return &published;
#endif
}
#endif
void* SIM_HandleMessage(int, int, const unsigned char*) { std::abort(); }
void* SIM_BeginSave(int*, int, int) { std::abort(); }
void SIM_EndSave() { std::abort(); }
}
