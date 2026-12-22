#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace {
bool captured = false;
unsigned seed = 0;
int state = 0;
int reads = 0;
int update = 0;
bool saving = false;
void (*callback)(int, void*) = nullptr;
std::array<unsigned char, 1325> snapshot{};
void require(bool value) { if (!value) std::abort(); }
std::uint32_t word(const unsigned char* data) { std::uint32_t v; std::memcpy(&v, data, 4); return v; }
void put(std::size_t offset, std::uint32_t value) { std::memcpy(snapshot.data() + offset, &value, 4); }
}
extern "C" {
void SIM_Initialize(void (*fn)(int, void*)) {
    require(state == 0 && fn != nullptr);
    callback = fn;
    state = 1;
}
void SIM_Shutdown() {
    if (captured) require(state == 7);
    require(state >= 1 && state <= 8 && !saving);
    state = 9;
}
void* SIM_HandleMessage(int id, int length, const unsigned char* bytes) {
    if (captured) {
        if (state == 4) {
            require(id == -931446686 && reads == 2 && length == 0 && bytes == nullptr);
        } else if (state == 5) {
            require(id == -775326397 && length == 28 && word(bytes) == 0x3e000000);
        } else {
            require(state == 6 && id == 1078620451 && length == 6 && bytes[5] == 6);
            update = 2; // An observation, not a verified substep count.
        }
        ++state;
        return &update;
    }
    require(bytes != nullptr);
    if (id == 1108437482) {
        require(state == 1 && (length == 168 || length == 332));
        require(length == 4 + 164 * static_cast<int>(word(bytes)) && word(bytes + 4) == 758759285);
        state = 2;
    } else if (id == 825301935) {
        require(state == 2 && length == 4 && word(bytes) == 0);
        state = 3;
    } else if (id == 2062421945) {
        require(state == 3 && length == 654 && word(bytes) == 4 && word(bytes + 4) == 4);
        require(word(bytes + 8) == 12345 && bytes[12] == 0 && bytes[13] == 1);
        for (int i = 0; i < 16; ++i) {
            const auto* cell = bytes + 14 + i * 16;
            require(cell[0] == 0 && cell[1] == 0 && cell[3] == 255 && word(cell + 8) == 0 && word(cell + 12) == 0);
            require(bytes[14 + 16 * 16 + i * 12] == 255);
            require(word(bytes + 14 + 16 * (16 + 12) + i * 12) == 0);
        }
        state = 4;
#ifdef REPLAY_callback
        callback(0, nullptr);
#endif
    } else if (id == -931446686) {
        require(state == 4 && reads == 2 && !saving && length == 4 && word(bytes) == 0);
        state = 5;
        return &update;
    } else if (id == -775326397) {
        require(state == 5 && length == 28);
        for (int i = 0; i < length; ++i) require(bytes[i] == 0);
        state = 6;
    } else if (id == 1078620451) {
        require((state == 6 || state == 7) && length == 16);
        for (int i = 0; i < length; ++i) require(bytes[i] == 0);
        update = state == 6 ? 1 : 0;
        ++state;
#ifdef REPLAY_null_update
        return nullptr;
#endif
#ifdef REPLAY_counter
        update = 2;
#endif
        return &update;
    } else require(false);
    return nullptr;
}
void* SIM_HandleMessages(int id, int length, int count, const unsigned char* bytes) {
    require(state == 3 && id == 2062421945 && length == 257 && count == 1);
    require(word(bytes) == 3 && word(bytes + 4) == 2 && bytes[256] == 73);
    state = 4;
    seed = word(bytes + 8);
    require(seed >= 42 && seed <= 44);
    captured = true;
    return nullptr;
}
void* SIM_BeginSave(int* size, int x, int y) {
    require(state == 4 && !saving && x == 0 && y == 0);
    saving = true;
    ++reads;
    snapshot.fill(0);
    std::memcpy(snapshot.data(), "SIMSAVE\0", 8);
    put(8, 15); put(12, 6); put(16, 6);
    *size = snapshot.size();
    if (captured) { put(12, 5); put(16, 4); *size = 29 + 36 * 5 * 4; }
    if (captured) {
        for (int i : {6, 7, 8, 11, 12, 13}) put(29 + 16 * i, 758759285);
        put(29 + 16 * 7, 0x80000001u);
        put(29 + 4, 0xffffffffu); // ignored border
        put(29 + 8, 0x7f800000u); // border mass excluded
        if (seed == 43) {
            put(29 + 16 * 6 + 8, 0x3f800000u); // 1
            put(29 + 16 * 7 + 8, 0x40a00000u); // 5
        } else if (seed == 44) {
            put(29 + 16 * 6 + 8, 0x7fc00000u); // NaN
            put(29 + 16 * 7 + 8, 0xc0000000u); // -2
        }
        put(29 + 16 * 13 + 4, 0x43960000u); // 300 K at interior (2,1)
    }
#ifdef REPLAY_snapshot_size
    *size = -1;
#endif
#ifdef REPLAY_snapshot_header
    put(8, 14);
#endif
#ifdef REPLAY_snapshot_change
    snapshot[30] = static_cast<unsigned char>(reads);
#endif
    return snapshot.data();
}
void SIM_EndSave() { require(saving); saving = false; }
// Checks error-path cleanup as well as the successful path.
__attribute__((destructor)) void check_cleanup() { require(state == 0 || state == 9); }
}
