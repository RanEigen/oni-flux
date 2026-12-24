#include "frame_inputs.hpp"
#include "native_support.hpp"
#include <charconv>
#include <cmath>
#include <sstream>

using namespace oni::native;
namespace {
using Bytes = std::vector<unsigned char>;
constexpr std::size_t limit = 64 * 1024 * 1024;
std::uint32_t word(const unsigned char* data) {
    std::uint32_t value;
    std::memcpy(&value, data, 4);
    return value;
}
std::uint16_t index(const unsigned char* data) {
    std::uint16_t value;
    std::memcpy(&value, data, 2);
    return value;
}
float real(const unsigned char* data) { return std::bit_cast<float>(word(data)); }
std::uint64_t sequence(std::string_view line) {
    const auto position = line.find("sequence=");
    require(position != line.npos, "missing sequence in capture trace");
    line.remove_prefix(position + 9);
    std::uint64_t value = 0;
    const auto result = std::from_chars(line.data(), line.data() + line.size(), value);
    require(result.ec == std::errc{} && result.ptr == line.data() + line.size(), "invalid capture sequence");
    return value;
}
}

FrameInputs oni::native::read_frame_inputs(const std::filesystem::path& directory, bool require_calls,
                                                FrameScope scope) {
    FrameInputs result;
    auto& files = result.files;
    for (auto name : {"elements", "diseases", "cells", "frame", "visibility"})
        files[name] = read_blob(directory / (std::string(name) + ".bin"), 1, limit);
    files["start"] = read_blob(directory / "start.bin", 0, 0);
    const auto& elements = files.at("elements");
    const auto& diseases = files.at("diseases");
    const auto& cells = files.at("cells");
    const auto& frame = files.at("frame");
    require(elements.size() >= 4 && diseases.size() >= 4, "short table header");
    const auto element_count = word(elements.data()), disease_count = word(diseases.data());
    require(element_count > 0 && element_count <= 65535 && element_count <= (elements.size() - 4) / 164,
            "invalid element table length or count");
    require(disease_count <= 255, "invalid disease table count");
    require(cells.size() >= 14, "short initial grid header");
    const auto width = word(cells.data()), height = word(cells.data() + 4);
    require(width > 0 && height > 0 && width <= 4096 && height <= 4096, "invalid grid dimensions");
    const auto count = static_cast<std::size_t>(width) * height;
    require(count <= (limit - 14) / 40, "initial grid exceeds payload limit");
    const auto required = 14 + count * 40;
    require(cells.size() >= required && cells.size() - required <= 64, "initial grid payload length mismatch");
    require(cells[12] <= 1 && cells[13] <= 1, "invalid initialization flags");
    require(files.at("start").empty(), "invalid Start payload length");
    require(!frame.empty() && frame.size() % 28 == 0, "invalid NewGameFrame payload length");
    require(files.at("visibility").size() == count, "visibility length disagrees with grid");
    std::size_t invalid_indices = 0, nonfinite = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const auto* cell = cells.data() + 14 + 16 * i;
        const auto* disease = cells.data() + 14 + 16 * count + 12 * i;
        const auto* wall = cells.data() + 14 + 28 * count + 12 * i;
        invalid_indices += index(cell) >= element_count;
        invalid_indices += index(wall) >= element_count;
        invalid_indices += disease[0] != 255 && disease[0] >= disease_count;
        nonfinite += !std::isfinite(real(cell + 8));
        nonfinite += !std::isfinite(real(cell + 12));
        nonfinite += !std::isfinite(real(wall + 4));
        nonfinite += !std::isfinite(real(wall + 8));
    }
    bool positive_time = true, positive_region = false, region_bounds_valid = true;
    for (std::size_t offset = 0; offset < frame.size(); offset += 28) {
        const auto* data = frame.data() + offset;
        positive_time &= std::isfinite(real(data)) && real(data) > 0;
        const auto x0 = std::bit_cast<std::int32_t>(word(data + 4));
        const auto y0 = std::bit_cast<std::int32_t>(word(data + 8));
        const auto x1 = std::bit_cast<std::int32_t>(word(data + 12));
        const auto y1 = std::bit_cast<std::int32_t>(word(data + 16));
        region_bounds_valid &= x0 >= 0 && y0 >= 0 && x1 >= x0 && y1 >= y0 &&
            static_cast<std::uint32_t>(x1) <= width + 2 && static_cast<std::uint32_t>(y1) <= height + 2;
        positive_region |= x1 > x0 && y1 > y0;
    }
    const auto raw_trace = read_blob(directory / "capture.log", 1, 16 * 1024 * 1024);
    std::istringstream trace(std::string(raw_trace.begin(), raw_trace.end()));
    const std::array<std::string_view, 6> markers{
        "ONI_ELEMENTS ", "ONI_DISEASES ", "ONI_CELLS ", "ONI_START ", "ONI_FRAME ", "ONI_VISIBILITY "};
    std::array<std::uint64_t, 6> positions{};
    std::size_t sessions = 0, unsupported = 0;
    constexpr std::array names{"elements", "diseases", "cells", "start", "frame", "visibility"};
    constexpr std::array ids{1108437482u, 825301935u, 2062421945u, 3363520610u, 3519640899u, 1078620451u};
    std::size_t calls = 0;
    bool completed = false;
    for (std::string line; std::getline(trace, line);) {
        require(!line.starts_with("ONI_SETUP_REJECTED"), "capture trace records a rejected session");
        sessions += line.starts_with("ONI_INITIALIZE ");
        if (require_calls && (line.starts_with("ONI_MESSAGE ") || line.starts_with("ONI_BATCH "))) {
            require(sessions == 1 && !completed && calls < names.size(), "unexpected captured call");
            const bool batch = line.starts_with("ONI_BATCH ");
            const auto expected = std::string(batch ? "ONI_BATCH " : "ONI_MESSAGE ") +
                "sequence=" + std::to_string(calls + 1) + " id=" + std::to_string(ids[calls]) +
                " length=" + std::to_string(files.at(names[calls]).size()) + " count=1";
            require(line == expected, "captured call disagrees with payload");
            result.batch[calls++] = batch;
        }
        unsupported += line.starts_with("ONI_UNSUPPORTED ");
        completed |= line == "ONI_FIRST_FRAME_COMPLETE session=1";
        for (std::size_t i = 0; i < markers.size(); ++i) {
            if (line.starts_with(markers[i])) {
                require(positions[i] == 0, "duplicate payload marker in trace");
                positions[i] = sequence(line);
                if (require_calls) {
                    require(calls == i + 1 && positions[i] == calls, "payload marker out of sequence");
                }
            }
        }
    }
    require(sessions == 1 && completed, "missing same-session first-frame completion");
    std::uint64_t previous = 0;
    for (const auto value : positions) {
        require(value > previous, "missing or reordered input in capture trace");
        previous = value;
    }
    const bool valid = unsupported == 0 && invalid_indices == 0 && nonfinite == 0 &&
        positive_time && positive_region && region_bounds_valid;
    // Preserve the original report and native replay gate for multi-record inputs.
    const bool complete = valid && frame.size() == 28;
    if (require_calls) {
        const bool regions = scope == FrameScope::conduction_regions && valid && !result.batch[4];
        require(calls == 6 && (complete || regions), "incomplete first-frame inputs");
    }
    std::ostringstream report;
    report << "{\"format\":\"oni-first-frame-input-check-v1\",\"status\":\"structurally-checked\","
           << "\"known_inputs_complete\":" << (complete ? "true" : "false") << ','
           << "\"width\":" << width << ",\"height\":" << height << ','
           << "\"trailing_capacity_bytes\":" << cells.size() - required << ','
           << "\"regions\":" << frame.size() / 28 << ",\"unsupported_calls\":" << unsupported << ','
           << "\"out_of_table_indices\":" << invalid_indices << ",\"nonfinite_values\":" << nonfinite << ','
           << "\"positive_elapsed\":" << (positive_time ? "true" : "false") << ','
           << "\"positive_region\":" << (positive_region ? "true" : "false") << ','
           << "\"region_bounds_valid\":" << (region_bounds_valid ? "true" : "false") << ','
           << "\"outputs_captured\":false,\"physics_steps_verified\":0,\"payloads\":{";
    bool first = true;
    for (const auto& [name, bytes] : files) {
        report << (first ? "" : ",") << quote(name) << ":{\"bytes\":" << bytes.size()
               << ",\"sha256\":" << quote(sha256(bytes)) << "}";
        first = false;
    }
    report << "},\"trace_sha256\":" << quote(sha256(raw_trace)) << "}\n";
    result.report = report.str();
    result.complete = complete;
    return result;
}
