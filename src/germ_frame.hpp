#pragma once

#include "frame_inputs.hpp"
#include "germ_merge.hpp"

#include <cstddef>
#include <cstring>
#include <stdexcept>
#include <type_traits>

namespace oni_flux {

// Only for a structurally checked, fingerprint-matched first frame.
// The wire array starts at an unaligned offset and is not an array of C++ objects.
inline std::vector<GermCount> initial_germs(const oni::native::FrameInputs& frame,
                                            std::size_t count_offset) {
    const auto& cells = frame.files.at("cells");
    const auto size = frame.files.at("visibility").size();
    if (!frame.complete || !size || cells.size() < 14 || size > (cells.size() - 14) / 40 ||
        !count_offset || count_offset > 8)
        throw std::invalid_argument("invalid game counter layout");
    std::vector<GermCount> grid(size);
    for (std::size_t i = 0; i < size; ++i) {
        const auto* record = cells.data() + 14 + 16 * size + 12 * i;
        auto& cell = grid[i];
        cell.id = record[0];
        std::memcpy(&cell.count, record + count_offset, sizeof(cell.count));
        if (cell.count < 0 || (cell.id == 255 && cell.count != 0))
            throw std::invalid_argument("invalid counter at cell=" + std::to_string(i));
    }
    return grid;
}

} // namespace oni_flux
