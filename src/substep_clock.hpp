#pragma once

#include <cmath>
#include <cstdint>
#include <stdexcept>

namespace oni_flux {

// One clock per simulation, shared by all regions. The caller identifies
// startup skips independently of the published frame count.
class SubstepClock {
public:
    [[nodiscard]] float remainder() const { return remainder_; }

    [[nodiscard]] std::uint32_t advance(float elapsed, bool startup_skip = false) {
        if (!std::isfinite(elapsed)) throw std::invalid_argument("nonfinite frame duration");
        if (startup_skip || elapsed <= 0) return 0;

        // Match the reference's binary32 division and separate rounded product.
        // Rounding near a boundary can leave a small negative residual.
        constexpr float period = 0.2f;
        const float accumulated = remainder_ + elapsed;
        const float ticks = accumulated / period;
        if (ticks >= 0x1p31f) throw std::overflow_error("frame substep count out of range");
        if (ticks < 1) {
            remainder_ = 0;
            return 1;
        }
        const auto count = static_cast<std::uint32_t>(ticks);
        const float consumed = static_cast<float>(count) * period;
        remainder_ = accumulated - consumed;
        return count;
    }

private:
    float remainder_ = 0;
};

} // namespace oni_flux
