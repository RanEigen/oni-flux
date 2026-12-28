#include <filesystem>
#include <fstream>
#include <string_view>
#include <vector>
#include <cstdint>
#include <cstring>

int main(int argc, char** argv) {
    if (argc != 3) return 2;
    const std::filesystem::path directory = argv[1];
    const std::string_view kind = argv[2];
    const bool regional = kind == "captured_two_steps" || kind == "captured_regions" || kind == "captured_reverse";
    const bool clamp = kind == "captured_clamp";
    std::vector<unsigned char> elements(168);
    std::uint32_t count = kind == "oversized_count" ? 65536 : 1;
    std::uint32_t vacuum = kind == "missing_vacuum" ? 0 : 758759285;
    std::memcpy(elements.data(), &count, 4);
    std::memcpy(elements.data() + 4, &vacuum, 4);
    if (kind.starts_with("captured")) {
        elements.resize(332);
        elements[0] = 2;
        const std::uint32_t second_id = 0x80000001u;
        std::memcpy(elements.data() + 168, &second_id, 4);
    }
    if (regional || clamp || kind == "captured_heat" || kind == "captured_bad_heat") {
        const float cp[] = {2, kind == "captured_bad_heat" ? 0.0f : 8.0f};
        std::memcpy(elements.data() + 4 + 12, cp, 4);
        std::memcpy(elements.data() + 168 + 12, cp + 1, 4);
        const float k[] = {1, 3};
        std::memcpy(elements.data() + 4 + 16, k, 4);
        std::memcpy(elements.data() + 168 + 16, k + 1, 4);
        const float gas[] = {1, 1, 2}, solid[] = {3, 1, 1};
        std::memcpy(elements.data() + 4 + 20, gas, 12);
        std::memcpy(elements.data() + 168 + 20, solid, 12);
        elements[4 + 32] = 0x81;
        elements[168 + 32] = 3;
        const float high = 298.f; // First cell crosses 301 K during conduction.
        std::memcpy(elements.data() + 4 + 40, &high, 4);
        const std::uint16_t targets[] = {0xffff, 1, 0xffff, 0xffff};
        std::memcpy(elements.data() + 4 + 44, targets, 4);
        std::memcpy(elements.data() + 168 + 44, targets + 2, 4);
    }
    if (kind == "truncated_elements") elements.resize(4);
    std::vector<unsigned char> diseases(kind == "empty_diseases" ? 0 : 4);
    for (const auto& [name, bytes] : {std::pair{"elements.bin", elements}, std::pair{"diseases.bin", diseases}}) {
        std::ofstream file(directory / name, std::ios::binary);
        file.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        if (!file) return 3;
    }
    if (!kind.starts_with("captured")) return 0;
    std::ofstream log(directory / "capture.log");
    log << "ONI_INITIALIZE session=1\n";
    int sequence = 0;
    auto call = [&](const char* marker, unsigned id, std::size_t size, bool batch = false) {
        ++sequence;
        log << (batch ? "ONI_BATCH" : "ONI_MESSAGE") << " sequence=" << sequence
            << " id=" << id << " length=" << size << " count=1\n"
            << "ONI_" << marker << " bytes=" << size << " sequence=" << sequence << '\n';
    };
    call("ELEMENTS", 1108437482u, elements.size());
    call("DISEASES", 825301935u, diseases.size());
    std::vector<unsigned char> cells(14 + 6 * 40 + 3);
    cells[0] = 3;
    cells[4] = 2;
    cells[8] = 42;
    if (kind == "captured_mass" || kind == "captured_invalid_mass") {
        cells[8] = kind == "captured_mass" ? 43 : 44;
        const float first = cells[8] == 43 ? 4.0f : -1.0f;
        const float second = 2.0f;
        std::memcpy(cells.data() + 14 + 12, &first, 4);
        std::memcpy(cells.data() + 14 + 16 + 12, &second, 4);
    }
    if (regional || clamp || kind == "captured_heat" || kind == "captured_bad_heat") {
        const float pair[] = {clamp ? 0.5f : 300.f, 4, clamp ? 10001.f : 400.f, 2};
        cells[14 + 3] = clamp ? 0 : 85;
        cells[14 + 16 + 3] = 255;
        std::memcpy(cells.data() + 14 + 8, pair, 8);
        std::memcpy(cells.data() + 14 + 16 + 8, pair + 2, 8);
    }
    cells[14 + 16] = 1; // Second element at (1,0).
    if (kind == "captured_element" || kind == "captured_drift") cells[14 + 16 * 5] = 1;
    for (int i = 0; i < 6; ++i) cells[14 + 96 + 12 * i] = 255;
    cells.back() = 73;
    const float temperature = 300.0f;
    std::memcpy(cells.data() + 14 + 16 * 5 + 8, &temperature, 4);
    if (kind == "captured_drift") {
        cells[14 + 16 * 3 + 15] = 128; // negative zero mass at (0,1)
        cells[14 + 16 * 5 + 8] ^= 1; // one temperature bit at (2,1)
        cells[14 + 16 * 5 + 12] = 1;
    }
    std::vector<unsigned char> frame(28);
    frame[3] = 62; // 0.125 seconds
    frame[12] = 3;
    frame[16] = 2;
    if (regional) {
        // Three occupied cells. Two regions share only the middle cell.
        const float third[] = {200, 4};
        std::memcpy(cells.data() + 14 + 32 + 8, third, 8);
        cells[14 + 32 + 3] = 255;
        frame.resize(56);
        const int left = kind == "captured_reverse" ? 28 : 0;
        const int right = 28 - left;
        frame[28 + 3] = 62;
        if (kind == "captured_two_steps") {
            const float elapsed = 0.4f; // Only the first record determines the frame clock.
            std::memcpy(frame.data(), &elapsed, sizeof(elapsed));
        }
        frame[left + 12] = 2;
        frame[left + 16] = 1;
        frame[right + 4] = 1;
        frame[right + 12] = 4; // Includes padding, clipped to width 3.
        frame[right + 16] = 1;
    }
    auto write = [&](const char* name, const std::vector<unsigned char>& data) {
        std::ofstream file(directory / name, std::ios::binary);
        file.exceptions(std::ios::failbit | std::ios::badbit);
        if (!data.empty()) file.write(reinterpret_cast<const char*>(data.data()), data.size());
    };
    write("cells.bin", cells);
    write("start.bin", {});
    write("frame.bin", frame);
    write("visibility.bin", {1, 2, 3, 4, 5, 6});
    call("CELLS", 2062421945u, cells.size(), true);
    call("START", 3363520610u, 0);
    call("FRAME", 3519640899u, kind == "captured_bad_call" ? 27 : frame.size());
    call("VISIBILITY", 1078620451u, 6);
    log << "ONI_FIRST_FRAME_COMPLETE session=1\n";
    return log ? 0 : 3;
}
