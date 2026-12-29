#pragma once
#include "ordered_conduction.hpp"
#include "conduction_patch.hpp"
#include "batch_check.hpp"
#include "transition_probe.hpp"
#include <vector>
#include <optional>

#include <cstddef>
#include <span>

namespace oni_flux {

// Fixed geometry and coefficients. No allocation or host upload between steps.
class CudaHeat {
public:
    static bool available();
    CudaHeat(std::size_t width, std::span<const double> initial,
             std::span<const double> capacity, double conductance, double seconds,
             std::span<const double> conductivity = {});
    ~CudaHeat();
    CudaHeat(const CudaHeat&) = delete;
    CudaHeat& operator=(const CudaHeat&) = delete;

    void advance();
    void download(std::span<double> output) const;

private:
    std::size_t width_, size_;
    double coupling_;
    double* current_ = nullptr;
    double* next_ = nullptr;
    double* capacity_ = nullptr;
    double* conductivity_ = nullptr;
};

// One region with precomputed contact coefficients, as in ordered_conduction.hpp.
class CudaConduction {
public:
    CudaConduction(std::size_t width, std::span<const ConductionCell> initial,
                   std::span<const TransitionRule> rules = {}, std::uint32_t elements = 0,
                   std::span<const ResidentMaterial> materials = {},
                   std::span<const float> specific_heat = {},
                   std::span<const ContactPair> pairs = {}, std::span<const TransitionRule> by_element = {});
    std::vector<TransitionHit> scan(ConductionRegion region);
    ~CudaConduction();
    CudaConduction(const CudaConduction&) = delete;
    CudaConduction& operator=(const CudaConduction&) = delete;
    void advance();
    void advance(ConductionRegion region);
    // No intermediate readback or event publication. Requires a closed local table.
    void advance_local(std::span<const ConductionRegion> schedule);
    // Diagnostic path only. One status readback at the end, no rollback on failure.
    void advance_local_checked(std::span<const ConductionRegion> schedule);
    void compare_local_events(std::span<const ConductionRegion> schedule, std::span<const BatchEvent> expected,
                              std::optional<TemperatureTrace> temperatures = std::nullopt,
                              std::span<const EnergyTarget> energy = {});
    // Commit only after the host has checked all hits and prepared the contact updates.
    void commit_local_hits(std::span<const ConductionPatch> patches);
    void download(std::span<ConductionCell> output) const;
    void download_materials(std::span<ResidentMaterial> output) const;

private:
    std::size_t width_, size_;
    ConductionCell* current_ = nullptr;
    ConductionCell* next_ = nullptr;
    ConductionPatch* patches_ = nullptr;
    std::size_t patch_capacity_ = 0;
    TransitionRule* rules_ = nullptr;
    TransitionHit* hits_ = nullptr;
    unsigned* count_ = nullptr;
    std::uint32_t elements_;
    ResidentMaterial* materials_ = nullptr;
    float* specific_heat_ = nullptr;
    ContactPair* pairs_ = nullptr;
    TransitionRule* by_element_ = nullptr;
    unsigned pending_ = 0;
    std::uint32_t* marks_ = nullptr;
    std::uint32_t batch_ = 0;
    bool local_only_ = false;
    bool rebuild_contacts_ = true;
    void begin_batch();
    FaultKey* fault_ = nullptr;
    void run_local(std::span<const ConductionRegion> schedule, bool checked,
                   const BatchEvent* events = nullptr, std::size_t count = 0, bool compare = false,
                   TemperatureView temperatures = {}, std::span<const EnergyTarget> energy = {});
};

} // namespace oni_flux
