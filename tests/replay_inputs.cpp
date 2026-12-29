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
    if (kind == "captured_heat" || kind == "captured_bad_heat") {
        const float cp[] = {2, kind == "captured_heat" ? 8.0f : 0.0f};
        std::memcpy(elements.data() + 4 + 12, cp, 4);
        std::memcpy(elements.data() + 168 + 12, cp + 1, 4);
    }
    if (kind == "truncated_elements") elements.resize(4);
    std::vector<unsigned char> diseases(kind == "empty_diseases" ? 0 : 4);
    const bool counters = kind.starts_with("captured_counter");
    if (counters) diseases[0] = 2;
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
    if (kind == "captured_heat" || kind == "captured_bad_heat") {
        const float pair[] = {300, 4, 400, 2};
        std::memcpy(cells.data() + 14 + 8, pair, 8);
        std::memcpy(cells.data() + 14 + 16 + 8, pair + 2, 8);
    }
    cells[14 + 16] = 1; // Second element at (1,0).
    if (kind == "captured_element" || kind == "captured_drift") cells[14 + 16 * 5] = 1;
    for (int i = 0; i < 6; ++i) cells[14 + 96 + 12 * i] = 255;
    if (counters) {
        auto* records = cells.data() + 14 + 96;
        records[0] = 1;
        records[4] = 99; // Decoy at the wrong offset.
        records[8] = 7;
        records[60] = kind == "captured_counter_empty" ? 255 : 0;
        const std::int32_t last = kind == "captured_counter_negative" ? -1 : 300;
        std::memcpy(records + 68, &last, 4);
    }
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
    call("FRAME", 3519640899u, kind == "captured_bad_call" ? 27 : 28);
    call("VISIBILITY", 1078620451u, 6);
    log << "ONI_FIRST_FRAME_COMPLETE session=1\n";
    return log ? 0 : 3;
}
