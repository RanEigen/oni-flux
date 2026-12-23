#pragma once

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

} // namespace oni_flux
