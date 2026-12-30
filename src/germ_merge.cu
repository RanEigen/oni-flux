#include <cuda_runtime.h>
#include "germ_diffusion.hpp"
#include "germ_events.hpp"

#include <algorithm>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <vector>

using namespace oni_flux;

namespace {

__global__ void mixed_grid(const GermCount* input, GermCount* output, const GermTile* tiles,
                           GermRegion region, unsigned size, const float* weights, unsigned types,
                           unsigned* faults) {
    const unsigned i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < size)
        faults[i] = diffuse_mixed(input, tiles, region, weights, types, i, output[i]);
}

__global__ void diffuse_grid(const GermCount* input, GermCount* output, const GermTile* tiles,
                             GermRegion region, unsigned size, std::uint8_t id) {
    const auto i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < size) output[i] = diffuse_counter(input, tiles, region, i, id);
}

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

int compare_diffusion_cuda(const std::vector<GermCount>& initial, const std::vector<GermTile>& tiles,
                           GermRegion region, std::uint8_t id, unsigned steps) try {
    validate_diffusion(initial, tiles, region, id);
    auto current = managed_copy(initial);
    auto next = managed_copy(initial);
    auto map = managed_copy(tiles);
    auto cpu = initial, output = initial;
    for (unsigned step = 0; step < steps; ++step) {
        diffuse_grid<<<(cpu.size() + 255) / 256, 256>>>(current.get(), next.get(), map.get(),
                                                       region, cpu.size(), id);
        check(cudaGetLastError());
        check(cudaDeviceSynchronize());
        for (unsigned i = 0; i < cpu.size(); ++i) {
            output[i] = diffuse_counter(cpu.data(), tiles.data(), region, i, id);
            if (next.get()[i] != output[i]) {
                std::cerr << "step=" << step + 1 << " cell=(" << i % region.width << ','
                          << i / region.width << ") field="
                          << (next.get()[i].count != output[i].count ? "count" : "id") << '\n';
                return 1;
            }
        }
        cpu.swap(output);
        current.swap(next);
    }
    std::cout << "cuda_diffusion_steps=" << steps << '\n';
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}

int compare_mixed_cuda(const std::vector<GermCount>& grid, const std::vector<GermTile>& tiles,
                       GermRegion r, const std::vector<float>& weights,
                       const std::vector<GermCount>& expected) try {
    validate_mixed(grid, tiles, r, weights);
    auto input = managed_copy(grid);
    auto output = managed_copy(grid);
    auto map = managed_copy(tiles);
    auto table = managed_copy(weights);
    auto errors = managed_copy(std::vector<unsigned>(grid.size(), ~0u));
    mixed_grid<<<(grid.size() + 255) / 256, 256>>>(input.get(), output.get(), map.get(), r,
                                                  grid.size(), table.get(), weights.size(), errors.get());
    check(cudaGetLastError());
    check(cudaDeviceSynchronize());
    for (unsigned i = 0; i < grid.size(); ++i) {
        const unsigned fault = errors.get()[i];
        if (fault || output.get()[i] != expected[i]) {
            std::cerr << "mixed step=1 cell=(" << i % r.width << ',' << i / r.width << ") field="
                      << (fault ? "direction" : output.get()[i].id != expected[i].id ? "id" : "count")
                      << " direction=" << fault << '\n';
            return 1;
        }
    }
    std::cout << "cuda_mixed_cells=" << grid.size() << '\n';
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
