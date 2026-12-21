// Synthetic wire payloads only; no game data or physics.
extern "C" {
void SIM_Initialize(void*) {}
void* SIM_HandleMessage(int, int, const unsigned char*) { return nullptr; }
void* SIM_HandleMessages(int, int, int, const unsigned char*) { return nullptr; }
}
