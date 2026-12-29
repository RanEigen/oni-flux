#include <cuda_runtime.h>

#include "cuda_heat.hpp"
#include "heat_cell.hpp"
#include "heat_step.hpp"

#include <memory>
#include <stdexcept>
#include <string>
#include <utility>

namespace oni_flux {
namespace {

void check(cudaError_t status, const char* operation) {
    if (status != cudaSuccess) {
        throw std::runtime_error(std::string(operation) + ": " + cudaGetErrorString(status));
    }
}

__global__ void exchange_heat(std::size_t width, std::size_t size, const double* current,
                              const double* capacity, double coupling, const double* conductivity,
                              double* next) {
    const std::size_t i = static_cast<std::size_t>(blockIdx.x) * blockDim.x + threadIdx.x;
    if (i < size) {
        next[i] = detail::heat_cell(i, width, size, current, capacity, coupling, conductivity);
    }
}

} // namespace

bool CudaHeat::available() {
    int count = 0;
    const auto status = cudaGetDeviceCount(&count);
    if (status == cudaErrorNoDevice) return false;
    check(status, "cudaGetDeviceCount");
    return count > 0;
}

CudaHeat::CudaHeat(std::size_t width, std::span<const double> initial,
                   std::span<const double> capacity, double conductance, double seconds,
                   std::span<const double> conductivity)
    : width_(width), size_(initial.size()), coupling_(conductance * seconds) {
    // Reuse the checked CPU step once at setup, outside the device loop.
    (void)heat_step(width, initial, capacity, conductance, seconds, conductivity);
    if (size_ > 256ULL * 2147483647ULL) throw std::length_error("heat grid too large");
    const auto bytes = initial.size_bytes();
    try {
        check(cudaMalloc(&current_, bytes), "allocate current");
        check(cudaMalloc(&next_, bytes), "allocate next");
        check(cudaMalloc(&capacity_, bytes), "allocate capacity");
        check(cudaMemcpy(current_, initial.data(), bytes, cudaMemcpyHostToDevice), "upload temperature");
        check(cudaMemcpy(capacity_, capacity.data(), bytes, cudaMemcpyHostToDevice), "upload capacity");
        if (!conductivity.empty()) {
            check(cudaMalloc(&conductivity_, bytes), "allocate conductivity");
            check(cudaMemcpy(conductivity_, conductivity.data(), bytes, cudaMemcpyHostToDevice),
                  "upload conductivity");
        }
    } catch (...) {
        cudaFree(conductivity_);
        cudaFree(capacity_);
        cudaFree(next_);
        cudaFree(current_);
        throw;
    }
}

CudaHeat::~CudaHeat() {
    cudaFree(conductivity_);
    cudaFree(capacity_);
    cudaFree(next_);
    cudaFree(current_);
}

void CudaHeat::advance() {
    constexpr unsigned threads = 256;
    const auto blocks = static_cast<unsigned>((size_ + threads - 1) / threads);
    exchange_heat<<<blocks, threads>>>(width_, size_, current_, capacity_, coupling_, conductivity_, next_);
    check(cudaGetLastError(), "launch exchange_heat");
    std::swap(current_, next_);
}

void CudaHeat::download(std::span<double> output) const {
    if (output.size() != size_) throw std::invalid_argument("heat download size mismatch");
    check(cudaMemcpy(output.data(), current_, output.size_bytes(), cudaMemcpyDeviceToHost),
          "download temperature");
}


namespace {
__global__ void scan_transitions(const ConductionCell* cells, const TransitionRule* rules,
                                 std::uint32_t elements, std::size_t width, ConductionRegion region,
                                 TransitionHit* hits, unsigned* count) {
    const auto j = static_cast<std::size_t>(blockIdx.x) * blockDim.x + threadIdx.x;
    const auto columns = region.x1 - region.x0;
    if (j >= columns * (region.y1 - region.y0)) return;
    const auto i = (region.y0 + j / columns) * width + region.x0 + j % columns;
    const auto choice = transition_choice(rules[i], cells[i].temperature, elements);
    if (choice.branch != Transition::none)
        hits[atomicAdd(count, 1u)] = {static_cast<std::uint32_t>(i), choice};
}

__global__ void update_local_phases(ConductionCell* cells, ResidentMaterial* materials,
                                    const float* specific_heat, const TransitionHit* hits,
                                    unsigned count, std::uint32_t* marks, std::uint32_t batch) {
    const auto i = static_cast<std::size_t>(blockIdx.x) * blockDim.x + threadIdx.x;
    if (i >= count) return;
    apply_local_hit(cells, materials, specific_heat, hits[i]);
    if (marks) marks[hits[i].cell] = batch;
}

__global__ void rebuild_changed_contacts(ConductionCell* cells, const ResidentMaterial* materials,
                                         TransitionRule* rules, const TransitionRule* by_element,
                                         const ContactPair* pairs, std::size_t elements, std::size_t width,
                                         std::size_t size, const TransitionHit* hits, unsigned count,
                                         const std::uint32_t* marks, std::uint32_t batch) {
    const auto i = static_cast<std::size_t>(blockIdx.x) * blockDim.x + threadIdx.x;
    if (i < count)
        rebuild_hit_contacts(cells, materials, rules, by_element, pairs, elements, width,
                             size, hits[i].cell, marks, batch);
}

__global__ void scatter_contacts(ConductionCell* current, TransitionRule* rules,
                                 const ConductionPatch* patches,
                                 std::size_t count) {
    const auto i = static_cast<std::size_t>(blockIdx.x) * blockDim.x + threadIdx.x;
    if (i >= count) return;
    apply_conduction_patch(current, rules, patches[i]);
}

// Diagnostic only. One block gives a fixed binary tree without a global
// floating-point atomic or an intermediate host synchronization.
__global__ void inspect_energy(const ConductionCell* cells, std::size_t size,
                               std::size_t slot, EnergyTarget target, FaultKey* first) {
    __shared__ double sums[energy_lanes];
    const auto lane = threadIdx.x;
    sums[lane] = lane_energy(cells, size, lane);
    __syncthreads();
    for (unsigned stride = energy_lanes / 2; stride; stride /= 2) {
        if (lane < stride) sums[lane] += sums[lane + stride];
        __syncthreads();
    }
    if (!lane) {
        const auto key = energy_fault(target, slot, sums[0]);
        if (key != no_fault) atomicMin(first, key);
    }
}

__global__ void inspect_batch(const ConductionCell* cells, const ResidentMaterial* materials,
                              std::size_t size, std::size_t slot, FaultKey* first) {
    const auto i = static_cast<std::size_t>(blockIdx.x) * blockDim.x + threadIdx.x;
    if (i >= size) return;
    const auto key = batch_fault(slot, i, cells[i], materials[i]);
    if (key != no_fault) atomicMin(first, key);
}

__global__ void conduct_local(const ConductionCell* input, ConductionCell* output,
                              ResidentMaterial* materials, const float* specific_heat,
                              const TransitionRule* table, std::uint32_t elements,
                              std::size_t width, std::size_t size, ConductionRegion region,
                              std::uint32_t* marks, std::uint32_t batch,
                              const BatchEvent* events, std::size_t count, std::size_t slot, FaultKey* first,
                              TemperatureView temperatures) {
    const auto i = static_cast<std::size_t>(blockIdx.x) * blockDim.x + threadIdx.x;
    if (i >= size) return;
    const auto choice = conduct_local_cell(input, output, materials, specific_heat, table, elements,
                                     width, region, i, marks, batch);
    if (first) {
        const auto key = event_fault(slot, i, choice, events, count);
        if (key != no_fault) atomicMin(first, key);
        const auto drift = temperature_fault(temperatures, region, slot, width, i, output[i].temperature);
        if (drift != no_fault) atomicMin(first, drift);
    }
}

__global__ void rebuild_marked(ConductionCell* cells, const ResidentMaterial* materials,
                               TransitionRule* rules, const TransitionRule* table,
                               const ContactPair* pairs, std::size_t elements, std::size_t width,
                               std::size_t size, ConductionRegion region,
                               const std::uint32_t* marks, std::uint32_t batch) {
    const auto j = static_cast<std::size_t>(blockIdx.x) * blockDim.x + threadIdx.x;
    const auto columns = region.x1 - region.x0;
    if (j >= columns * (region.y1 - region.y0)) return;
    const auto i = (region.y0 + j / columns) * width + region.x0 + j % columns;
    if (marks[i] == batch)
        rebuild_hit_contacts(cells, materials, rules, table, pairs, elements, width, size, i, marks, batch);
}

__global__ void conduct_region(const ConductionCell* input, ConductionCell* output,
                               std::size_t width, std::size_t size, ConductionRegion region) {
    const std::size_t i = static_cast<std::size_t>(blockIdx.x) * blockDim.x + threadIdx.x;
    if (i >= size) return;
    output[i] = input[i];
    output[i].temperature = ordered_conduction_cell(input, i, width, region);
}
} // namespace

CudaConduction::CudaConduction(std::size_t width, std::span<const ConductionCell> initial,
                               std::span<const TransitionRule> rules, std::uint32_t elements,
                               std::span<const ResidentMaterial> materials,
                               std::span<const float> specific_heat, std::span<const ContactPair> pairs,
                               std::span<const TransitionRule> by_element)
    : width_(width), size_(initial.size()), elements_(elements) {
    if (width == 0 || size_ == 0 || size_ % width || size_ > 256ULL * 2147483647ULL)
        throw std::invalid_argument("invalid conduction grid dimensions");
    if (!rules.empty() && (rules.size() != size_ || !elements || size_ > UINT32_MAX))
        throw std::invalid_argument("invalid transition rules");
    if ((!materials.empty() || !specific_heat.empty()) &&
        (rules.empty() || materials.size() != size_ || specific_heat.size() != elements))
        throw std::invalid_argument("invalid resident material dimensions");
    if (!pairs.empty() || !by_element.empty()) validate_pair_table(materials, elements, pairs, by_element);
    local_only_ = !pairs.empty() && can_batch_local(materials, by_element);
    rebuild_contacts_ = has_transition_targets(by_element);
    try {
        check(cudaMalloc(&current_, initial.size_bytes()), "allocate conduction input");
        check(cudaMalloc(&next_, initial.size_bytes()), "allocate conduction output");
        check(cudaMemcpy(current_, initial.data(), initial.size_bytes(), cudaMemcpyHostToDevice),
              "upload conduction grid");
        if (!pairs.empty()) {
            if (local_only_) check(cudaMalloc(&fault_, sizeof(FaultKey)), "allocate batch fault");
            check(cudaMalloc(&marks_, size_ * sizeof(*marks_)), "allocate phase marks");
            check(cudaMalloc(&pairs_, pairs.size_bytes()), "allocate pair table");
            check(cudaMalloc(&by_element_, by_element.size_bytes()), "allocate element rules");
            check(cudaMemcpy(pairs_, pairs.data(), pairs.size_bytes(), cudaMemcpyHostToDevice),
                  "upload pair table");
            check(cudaMemcpy(by_element_, by_element.data(), by_element.size_bytes(), cudaMemcpyHostToDevice),
                  "upload element rules");
        }
        if (!materials.empty()) {
            check(cudaMalloc(&materials_, materials.size_bytes()), "allocate phase cells");
            check(cudaMalloc(&specific_heat_, specific_heat.size_bytes()), "allocate specific heats");
            check(cudaMemcpy(materials_, materials.data(), materials.size_bytes(), cudaMemcpyHostToDevice),
                  "upload phase cells");
            check(cudaMemcpy(specific_heat_, specific_heat.data(), specific_heat.size_bytes(), cudaMemcpyHostToDevice),
                  "upload specific heats");
        }
        if (!rules.empty()) {
            check(cudaMalloc(&rules_, rules.size_bytes()), "allocate transition rules");
            check(cudaMalloc(&hits_, size_ * sizeof(TransitionHit)), "allocate transition hits");
            check(cudaMalloc(&count_, sizeof(unsigned)), "allocate transition count");
            check(cudaMemcpy(rules_, rules.data(), rules.size_bytes(), cudaMemcpyHostToDevice),
                  "upload transition rules");
        }
    } catch (...) {
        cudaFree(fault_);
        cudaFree(marks_);
        cudaFree(pairs_);
        cudaFree(by_element_);
        cudaFree(materials_);
        cudaFree(specific_heat_);
        cudaFree(count_);
        cudaFree(hits_);
        cudaFree(rules_);
        cudaFree(next_);
        cudaFree(current_);
        throw;
    }
}

CudaConduction::~CudaConduction() {
    cudaFree(fault_);
    cudaFree(marks_);
    cudaFree(pairs_);
    cudaFree(by_element_);
    cudaFree(materials_);
    cudaFree(specific_heat_);
    cudaFree(count_);
    cudaFree(hits_);
    cudaFree(rules_);
    cudaFree(patches_);
    cudaFree(next_);
    cudaFree(current_);
}

void CudaConduction::advance() {
    advance({0, 0, width_, size_ / width_});
}

void CudaConduction::advance(ConductionRegion region) {
    pending_ = 0;
    if (!region.valid(width_, size_ / width_)) throw std::invalid_argument("invalid conduction region");
    if (region.x0 == region.x1 || region.y0 == region.y1) return;
    // Copy unchanged cells too: the next rectangle can overlap this one.
    const auto blocks = static_cast<unsigned>((size_ + 255) / 256);
    conduct_region<<<blocks, 256>>>(current_, next_, width_, size_, region);
    check(cudaGetLastError(), "launch ordered conduction");
    std::swap(current_, next_);
}

// Atomic append order is arbitrary. A preceding scatter updates rules in the same stream.
std::vector<TransitionHit> CudaConduction::scan(ConductionRegion region) {
    pending_ = 0;
    if (!rules_ || !region.valid(width_, size_ / width_))
        throw std::invalid_argument("missing rules or invalid probe region");
    const auto area = (region.x1 - region.x0) * (region.y1 - region.y0);
    if (!area) return {};
    check(cudaMemset(count_, 0, sizeof(unsigned)), "reset transition count");
    const auto blocks = static_cast<unsigned>((area + 255) / 256);
    scan_transitions<<<blocks, 256>>>(current_, rules_, elements_, width_, region, hits_, count_);
    check(cudaGetLastError(), "launch transition scan");
    unsigned count = 0;
    check(cudaMemcpy(&count, count_, sizeof(count), cudaMemcpyDeviceToHost), "read transition count");
    if (count > area) throw std::runtime_error("invalid transition count");
    std::vector<TransitionHit> result(count);
    if (count)
        check(cudaMemcpy(result.data(), hits_, count * sizeof(TransitionHit), cudaMemcpyDeviceToHost),
              "read transition hits");
    pending_ = count;
    return result;
}

void CudaConduction::begin_batch() {
    if (batch_ == UINT32_MAX) batch_ = 0;
    if (!batch_) check(cudaMemsetAsync(marks_, 0, size_ * sizeof(*marks_)), "reset phase marks");
    ++batch_;
}

void CudaConduction::advance_local(std::span<const ConductionRegion> schedule) {
    run_local(schedule, false);
}

void CudaConduction::advance_local_checked(std::span<const ConductionRegion> schedule) {
    run_local(schedule, true);
}

void CudaConduction::compare_local_events(std::span<const ConductionRegion> schedule,
                                          std::span<const BatchEvent> expected,
                                          std::optional<TemperatureTrace> temperatures,
                                          std::span<const EnergyTarget> energy) {
    validate_energy(energy, schedule.size());
    validate_events(expected, schedule, width_, size_, elements_);
    TemperatureView view;
    float* samples = nullptr;
    if (temperatures) {
        validate_temperatures(*temperatures, schedule, width_, size_ / width_);
        if (!temperatures->values.empty())
            check(cudaMalloc(&samples, temperatures->values.size_bytes()), "allocate temperature trace");
        view = {samples, temperatures->strict, temperatures->limit};
    }
    std::unique_ptr<float, decltype(&cudaFree)> storage(samples, &cudaFree);
    if (samples)
        check(cudaMemcpy(samples, temperatures->values.data(), temperatures->values.size_bytes(),
                         cudaMemcpyHostToDevice), "upload temperature trace");
    BatchEvent* data = nullptr;
    if (!expected.empty()) check(cudaMalloc(&data, expected.size_bytes()), "allocate batch events");
    std::unique_ptr<BatchEvent, decltype(&cudaFree)> owner(data, &cudaFree);
    if (data) check(cudaMemcpy(data, expected.data(), expected.size_bytes(), cudaMemcpyHostToDevice),
                    "upload reference events");
    run_local(schedule, true, data, expected.size(), true, view, energy);
}

void CudaConduction::run_local(std::span<const ConductionRegion> schedule, bool checked,
                               const BatchEvent* events, std::size_t count, bool compare,
                               TemperatureView temperatures, std::span<const EnergyTarget> energy) {
    if (!local_only_) throw std::logic_error("local batch requires event-free resident materials");
    for (const auto region : schedule)
        if (!region.valid(width_, size_ / width_)) throw std::invalid_argument("invalid batch region");
    pending_ = 0;
    const auto blocks = static_cast<unsigned>((size_ + 255) / 256);
    if (checked) {
        if (schedule.size() > max_checked_slots) throw std::length_error("batch schedule too long");
        check(cudaMemsetAsync(fault_, 0xff, sizeof(FaultKey)), "clear batch fault");
        inspect_batch<<<blocks, 256>>>(current_, materials_, size_, 0, fault_);
        check(cudaGetLastError(), "inspect initial batch grid");
    }
    const auto check_energy = [&](std::size_t slot) {
        if (energy.empty()) return;
        inspect_energy<<<1, energy_lanes>>>(current_, size_, slot, energy[slot - 1], fault_);
        check(cudaGetLastError(), "inspect batch energy");
    };
    std::size_t slot = 0;
    for (const auto region : schedule) {
        ++slot;
        const auto area = (region.x1 - region.x0) * (region.y1 - region.y0);
        if (!area) {
            check_energy(slot);
            continue;
        }
        if (rebuild_contacts_) begin_batch();
        conduct_local<<<blocks, 256>>>(current_, next_, materials_, specific_heat_, by_element_,
                                       elements_, width_, size_, region, marks_, batch_,
                                       events, count, slot, compare ? fault_ : nullptr, temperatures);
        check(cudaGetLastError(), "launch local conduction");
        if (temperatures.values) temperatures.values += area;
        if (rebuild_contacts_) {
            const auto active = static_cast<unsigned>((area + 255) / 256);
            rebuild_marked<<<active, 256>>>(next_, materials_, rules_, by_element_, pairs_, elements_,
                                            width_, size_, region, marks_, batch_);
            check(cudaGetLastError(), "launch marked contacts");
        }
        std::swap(current_, next_);
        check_energy(slot);
        if (checked) {
            inspect_batch<<<blocks, 256>>>(current_, materials_, size_, slot, fault_);
            check(cudaGetLastError(), "inspect batch grid");
        }
    }
    if (checked) {
        FaultKey first;
        check(cudaMemcpy(&first, fault_, sizeof(first), cudaMemcpyDeviceToHost), "read batch fault");
        check_batch_result(first, width_);
    }
}

void CudaConduction::commit_local_hits(std::span<const ConductionPatch> patches) {
    if (!pending_ && patches.empty()) return;
    if (!materials_ || !pending_)
        throw std::logic_error("local commit requires a current scan and resident materials");
    if (pairs_ && !patches.empty()) throw std::invalid_argument("unexpected patches for resident contacts");
    validate_patches(patches, size_);
    if (patches.size() > patch_capacity_) {
        ConductionPatch* larger = nullptr;
        check(cudaMalloc(&larger, patches.size_bytes()), "allocate conduction patches");
        cudaFree(patches_);
        patches_ = larger;
        patch_capacity_ = patches.size();
    }
    if (!patches.empty())
        check(cudaMemcpy(patches_, patches.data(), patches.size_bytes(), cudaMemcpyHostToDevice),
              "upload conduction patches");
    // Same stream as scan. Each cell appears at most once in the resident hit list.
    const auto phase_blocks = static_cast<unsigned>((static_cast<std::size_t>(pending_) + 255) / 256);
    // Zero is reserved for untouched cells. Clear only initially and on wrap.
    if (marks_) begin_batch();
    const auto count = pending_;
    update_local_phases<<<phase_blocks, 256>>>(current_, materials_, specific_heat_, hits_,
                                               count, marks_, batch_);
    pending_ = 0;
    check(cudaGetLastError(), "launch local phase changes");
    if (pairs_) {
        rebuild_changed_contacts<<<phase_blocks, 256>>>(current_, materials_, rules_, by_element_,
                                                        pairs_, elements_, width_, size_, hits_,
                                                        count, marks_, batch_);
        check(cudaGetLastError(), "launch resident contact rebuild");
        return;
    }
    if (patches.empty()) return;
    // The next advance overwrites every output cell from current_.
    const auto blocks = static_cast<unsigned>((patches.size() + 255) / 256);
    scatter_contacts<<<blocks, 256>>>(current_, rules_, patches_, patches.size());
    check(cudaGetLastError(), "launch conduction scatter");
}

void CudaConduction::download(std::span<ConductionCell> output) const {
    if (output.size() != size_) throw std::invalid_argument("conduction download size mismatch");
    check(cudaMemcpy(output.data(), current_, output.size_bytes(), cudaMemcpyDeviceToHost),
          "download conduction grid");
}

void CudaConduction::download_materials(std::span<ResidentMaterial> output) const {
    if (!materials_ || output.size() != size_) throw std::invalid_argument("invalid material download");
    check(cudaMemcpy(output.data(), materials_, output.size_bytes(), cudaMemcpyDeviceToHost),
          "download phase cells");
}

} // namespace oni_flux
