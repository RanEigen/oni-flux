#include <cuda_runtime.h>

#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
void check(cudaError_t status, const char* operation) {
    if (status != cudaSuccess) {
        throw std::runtime_error(std::string(operation) + ": " + cudaGetErrorString(status));
    }
}

__global__ void transform(int* values, int count) {
    const int index = blockIdx.x * blockDim.x + threadIdx.x;
    if (index < count) values[index] = values[index] * 2 + 1;
}
} // namespace

int main() {
    int* device = nullptr;
    try {
        int count = 0;
        const auto status = cudaGetDeviceCount(&count);
        if (status == cudaErrorNoDevice || (status == cudaSuccess && count == 0)) {
            std::fprintf(stderr, "SKIP: no CUDA device accessible\n");
            return 77;
        }
        check(status, "cudaGetDeviceCount");
        check(cudaSetDevice(0), "cudaSetDevice");
        cudaDeviceProp properties{};
        check(cudaGetDeviceProperties(&properties, 0), "cudaGetDeviceProperties");
        int driver = 0;
        int runtime = 0;
        check(cudaDriverGetVersion(&driver), "cudaDriverGetVersion");
        check(cudaRuntimeGetVersion(&runtime), "cudaRuntimeGetVersion");
        std::printf("GPU=%s compute=%d.%d memory_bytes=%zu driver_api=%d runtime=%d\n",
                    properties.name, properties.major, properties.minor,
                    properties.totalGlobalMem, driver, runtime);

        // Non-multiple of block size exercises the final block's bounds check.
        constexpr int size = 1003;
        std::vector<int> values(size);
        for (int i = 0; i < size; ++i) values[i] = i * 3 - 7;
        const auto bytes = values.size() * sizeof(int);
        check(cudaMalloc(reinterpret_cast<void**>(&device), bytes), "cudaMalloc");
        check(cudaMemcpy(device, values.data(), bytes, cudaMemcpyHostToDevice), "upload");
        transform<<<(size + 255) / 256, 256>>>(device, size);
        check(cudaGetLastError(), "kernel launch");
        check(cudaDeviceSynchronize(), "kernel execution");
        check(cudaMemcpy(values.data(), device, bytes, cudaMemcpyDeviceToHost), "download");
        for (int i = 0; i < size; ++i) {
            const int expected = (i * 3 - 7) * 2 + 1;
            if (values[i] != expected) {
                throw std::runtime_error("first mismatch at index " + std::to_string(i));
            }
        }
        const auto free_status = cudaFree(device);
        device = nullptr;
        check(free_status, "cudaFree");
        std::printf("PASS: %d integer results match CPU expectations\n", size);
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        if (device != nullptr) {
            const auto status = cudaFree(device);
            if (status != cudaSuccess) std::fprintf(stderr, "cleanup: %s\n", cudaGetErrorString(status));
        }
        return 1;
    }
}
