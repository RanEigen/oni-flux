#pragma once
#include <array>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace oni::native {
enum class FrameScope { single, conduction_regions };
struct FrameInputs {
    std::map<std::string, std::vector<unsigned char>> files;
    std::array<bool, 6> batch{};
    std::string report;
    bool complete{};
};
FrameInputs read_frame_inputs(const std::filesystem::path& directory, bool require_calls,
                              FrameScope scope = FrameScope::single);
}
