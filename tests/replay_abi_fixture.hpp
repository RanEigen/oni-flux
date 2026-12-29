#pragma once
#include <cstdint>
// Owned, synthetic wire declarations for checking the replay boundary only.
namespace oni_sim {
enum class SimMessageHash : std::int32_t {
    Elements_CreateTable = 1108437482,
    Disease_CreateTable = 825301935,
    SimData_InitializeFromCells = 2062421945,
    Start = -931446686,
    SimFrameManager_NewGameFrame = -775326397,
    PrepareGameData = 1078620451
};
struct Element {
    std::int32_t id;
    unsigned char pad[8];
    float fixtureHeat, fixtureConductivity;
    float gasSurfaceAreaMultiplier, liquidSurfaceAreaMultiplier, solidSurfaceAreaMultiplier;
    std::uint8_t state, reserved[3];
    float lowTemp, highTemp;
    std::uint16_t lowTempTransitionIdx, highTempTransitionIdx;
    unsigned char opaque[116];
};
struct Cell {
    std::uint16_t elementIdx;
    unsigned char properties, insulation, strengthInfo, reserved[3];
    float temperature, mass;
};
struct DiseaseCell { unsigned char diseaseIdx, opaque[11]; };
struct SimBackwall { std::uint16_t elementIdx; unsigned char opaque[10]; };
struct NewGameFrame { float elapsedSeconds; unsigned char opaque[24]; };
struct GameDataUpdate { std::int32_t numFramesProcessed; };
}
