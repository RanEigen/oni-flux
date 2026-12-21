// The actual game metadata header remains private; test builds use an owned fixture.
#include ONI_SIM_ABI_HEADER
#include <cstddef>

using namespace oni_sim;
static_assert(sizeof(Element) == 164 && offsetof(Element, id) == 0);
static_assert(sizeof(Cell) == 16 && offsetof(Cell, elementIdx) == 0);
static_assert(offsetof(Cell, insulation) == 3 && offsetof(Cell, temperature) == 8);
static_assert(offsetof(Cell, mass) == 12);
static_assert(sizeof(DiseaseCell) == 12 && offsetof(DiseaseCell, diseaseIdx) == 0);
static_assert(sizeof(SimBackwall) == 12 && offsetof(SimBackwall, elementIdx) == 0);
static_assert(sizeof(NewGameFrame) == 28 && offsetof(NewGameFrame, elapsedSeconds) == 0);
static_assert(offsetof(GameDataUpdate, numFramesProcessed) == 0);
static_assert(static_cast<int>(SimMessageHash::Elements_CreateTable) == 1108437482);
static_assert(static_cast<int>(SimMessageHash::Disease_CreateTable) == 825301935);
static_assert(static_cast<int>(SimMessageHash::SimData_InitializeFromCells) == 2062421945);
static_assert(static_cast<int>(SimMessageHash::Start) == -931446686);
static_assert(static_cast<int>(SimMessageHash::SimFrameManager_NewGameFrame) == -775326397);
static_assert(static_cast<int>(SimMessageHash::PrepareGameData) == 1078620451);
