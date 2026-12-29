#include <cuda_runtime.h>
#include "germ_events.hpp"

#include <algorithm>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <vector>

using namespace oni_flux;

namespace {

__global__ void merge_cells(GermCount* cells, unsigned size, const GermCount* input,
                            const unsigned* offsets, const float* weights, unsigned types,
                            unsigned* faults) {
    const unsigned i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < size)
        faults[i] = merge_germ_range(cells[i], input, offsets[i], offsets[i + 1], weights, types);
}

void check(cudaError_t status) {
    if (status != cudaSuccess) throw std::runtime_error(cudaGetErrorString(status));
}

template<class T>
auto managed_copy(const std::vector<T>& values) {
    T* p = nullptr;
    if (values.empty()) return std::unique_ptr<T, decltype(&cudaFree)>(nullptr, &cudaFree);
    check(cudaMallocManaged(&p, values.size() * sizeof(T)));
    std::unique_ptr<T, decltype(&cudaFree)> allocation(p, &cudaFree);
    std::copy(values.begin(), values.end(), p);
    return allocation;
}

} // namespace

// Keep the grid allocation across steps. Synchronize after each launch for
// correctness inspection only, never replace the device state with the oracle.
int compare_cuda(const std::vector<GermCount>& cells,
                 const std::vector<std::vector<GermEvent>>& steps,
                 const std::vector<float>& weights) try {
    int devices = 0;
    const auto status = cudaGetDeviceCount(&devices);
    if (status == cudaErrorNoDevice || (status == cudaSuccess && !devices)) return 77;
    check(status);
    auto grid = managed_copy(cells);
    auto table = managed_copy(weights);
    auto errors = managed_copy(std::vector<unsigned>(cells.size(), ~0u));
    auto expected = cells;
    for (std::size_t step = 0; step < steps.size(); ++step) {
        const auto batch = group_germ_events(cells.size(), steps[step]);
        const auto faults = apply_germ_events(expected, steps[step], weights);
        auto events = managed_copy(batch.values);
        auto bounds = managed_copy(batch.offsets);
        merge_cells<<<(cells.size() + 255) / 256, 256>>>(grid.get(), cells.size(), events.get(),
                                                        bounds.get(), table.get(), weights.size(), errors.get());
        check(cudaGetLastError());
        check(cudaDeviceSynchronize());
        for (std::size_t i = 0; i < cells.size(); ++i) {
            const auto cell = grid.get()[i];
            const auto fault = original_event(batch, i, errors.get()[i]);
            const auto field = fault != faults[i] ? "fault_position"
                             : cell.id != expected[i].id ? "id"
                             : cell.count != expected[i].count ? "count" : nullptr;
            if (field) {
                std::cerr << "step=" << step + 1 << " cell=" << i << " field=" << field
                          << " event=" << fault << " expected_event=" << faults[i] << '\n';
                return 1;
            }
        }
    }
    std::cout << "backend=cuda exact_cells=" << cells.size() << " steps=" << steps.size() << '\n';
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
