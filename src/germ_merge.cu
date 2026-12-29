#include <cuda_runtime.h>
#include "germ_merge.hpp"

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
    check(cudaMallocManaged(&p, values.size() * sizeof(T)));
    std::unique_ptr<T, decltype(&cudaFree)> allocation(p, &cudaFree);
    std::copy(values.begin(), values.end(), p);
    return allocation;
}

} // namespace

// Fixed correctness fixture only. The kernel accepts device-resident arrays.
int compare_cuda(const std::vector<GermCount>& cells, const std::vector<GermCount>& input,
                 const std::vector<unsigned>& offsets, const std::vector<float>& weights,
                 const std::vector<GermCount>& expected, const std::vector<unsigned>& faults) try {
    int devices = 0;
    const auto status = cudaGetDeviceCount(&devices);
    if (status == cudaErrorNoDevice || (status == cudaSuccess && !devices)) return 77;
    check(status);
    auto grid = managed_copy(cells);
    auto events = managed_copy(input);
    auto bounds = managed_copy(offsets);
    auto table = managed_copy(weights);
    auto errors = managed_copy(std::vector<unsigned>(cells.size(), ~0u));
    merge_cells<<<(cells.size() + 255) / 256, 256>>>(grid.get(), cells.size(), events.get(),
                                                    bounds.get(), table.get(), weights.size(), errors.get());
    check(cudaGetLastError());
    check(cudaDeviceSynchronize());
    for (unsigned i = 0; i < cells.size(); ++i) {
        const auto cell = grid.get()[i];
        const auto field = errors.get()[i] != faults[i] ? "fault_position"
                         : cell.id != expected[i].id ? "id"
                         : cell.count != expected[i].count ? "count" : nullptr;
        if (field) {
            std::cerr << "step=1 cell=" << i << " field=" << field << '\n';
            return 1;
        }
    }
    std::cout << "backend=cuda exact_cells=" << cells.size() << '\n';
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
