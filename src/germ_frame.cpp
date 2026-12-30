#include "germ_frame.hpp"
#include "native_support.hpp"
#include ONI_SIM_ABI_HEADER

using Record = oni_sim::DiseaseCell;
static_assert(std::is_standard_layout_v<Record> && sizeof(Record) == 12);
static_assert(offsetof(Record, diseaseIdx) == 0 && sizeof(Record::diseaseIdx) == 1);
static_assert(std::is_same_v<decltype(Record::ONI_GERM_COUNT_MEMBER), std::int32_t>);
constexpr auto count_offset = offsetof(Record, ONI_GERM_COUNT_MEMBER);
static_assert(count_offset > 0 && count_offset <= 8);

int main(int argc, char** argv) try {
    using namespace oni::native;
    require(argc == 4, "usage: oni-germ-frame DIR CHECK_SHA256 ABI_SHA256");
    require(std::string_view(argv[3]) == ONI_ABI_SHA256, "counter ABI fingerprint mismatch");
    const auto frame = read_frame_inputs(argv[1], true);
    const auto hash = sha256({frame.report.begin(), frame.report.end()});
    require(hash == argv[2], "input check SHA-256 mismatch");
    const auto grid = oni_flux::initial_germs(frame, count_offset);
    // No padding bytes in the digest. Include the geometry to distinguish reshapes.
    const auto& cells = frame.files.at("cells");
    std::vector<unsigned char> bytes(cells.begin(), cells.begin() + 8);
    bytes.reserve(8 + grid.size() * 5);
    std::uint64_t total = 0;
    for (const auto& cell : grid) {
        bytes.push_back(cell.id);
        for (unsigned shift = 0; shift < 32; shift += 8)
            bytes.push_back(static_cast<unsigned char>(cell.count >> shift));
        total += cell.count;
    }
    std::cout << "input_check_sha256=" << hash << " abi_sha256=" << ONI_ABI_SHA256
              << " cells=" << grid.size() << " total=" << total << " counters_sha256="
              << sha256(bytes) << " physics_steps_verified=0\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
