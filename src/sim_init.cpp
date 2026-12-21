#include "native_support.hpp"

using namespace oni::native;

namespace {
std::map<std::string, std::string> options(int argc, char** argv) {
    std::map<std::string, std::string> args;
    for (int i = 1; i < argc; i += 2) {
        const std::string key = argv[i];
        require(key == "--library" || key == "--expected-sha256" || key == "--build" || key == "--report",
                "unknown argument");
        require(i + 1 < argc && args.emplace(key, argv[i + 1]).second, "missing or duplicate argument");
    }
    require(args.size() == 4, "usage: oni-sim-init --library LIB --expected-sha256 HASH --build LABEL --report NEW.json");
    require(!args.at("--build").empty(), "build label must not be empty");
    auto& hash = args.at("--expected-sha256");
    require(hash.size() == 64 && std::all_of(hash.begin(), hash.end(), [](unsigned char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    }), "expected 64 hexadecimal digits for SHA-256");
    std::transform(hash.begin(), hash.end(), hash.begin(), [](unsigned char c) { return std::tolower(c); });
    return args;
}
} // namespace

int main(int argc, char** argv) try {
    const auto args = options(argc, argv);
    const auto path = std::filesystem::canonical(args.at("--library"));
    const std::filesystem::path report = args.at("--report");
    require(!std::filesystem::exists(report), "report already exists");
    auto bytes = read_library(path);
    check_elf(bytes);
    const auto fingerprint = sha256(bytes);
    require(fingerprint == args.at("--expected-sha256"), "library SHA-256 mismatch; native calls refused");

    Library library(path);
    const auto initialize = library.bind<Initialize>("SIM_Initialize");
    const auto shutdown = library.bind<Shutdown>("SIM_Shutdown");
    const auto allocate = library.bind<Messages>("SIM_HandleMessages");
    // Resolve the future replay boundary, but do not call it without real setup tables.
    (void)library.bind<Message>("SIM_HandleMessage");
    (void)library.bind<BeginSave>("SIM_BeginSave");
    (void)library.bind<EndSave>("SIM_EndSave");
    require(sha256(read_library(path)) == fingerprint, "library changed during loading");
    std::array<unsigned char, 10> payload{};
    constexpr std::int32_t width = 4;
    constexpr std::int32_t height = 4;
    std::memcpy(payload.data(), &width, sizeof(width));
    std::memcpy(payload.data() + 4, &height, sizeof(height));
    const auto input_hash = sha256({payload.begin(), payload.end()});
    {
        Session session(initialize, shutdown);
        require(allocate(1092408308, payload.size(), 1, payload.data()) != nullptr,
                "AllocateCells returned null");
        // Returned memory is library-owned. No unverified struct offsets are dereferenced.
    }
    require(callback_count.load(std::memory_order_relaxed) == 0, "native callback reported during initialization");
    require(sha256(read_library(path)) == fingerprint, "library changed during initialization");
    std::ofstream output(report, std::ios::out | std::ios::noreplace);
    require(static_cast<bool>(output), "cannot create new report");
    output << "{\"format\":\"oni-sim-init-v1\",\"status\":\"initialized\","
           << "\"build_label\":" << quote(args.at("--build")) << ','
           << "\"library_sha256\":" << quote(fingerprint) << ','
           << "\"input_kind\":\"synthetic-empty-allocation\","
           << "\"allocation_sha256\":" << quote(input_hash) << ','
           << "\"build_label_source\":\"caller\",\"loader_version\":\"0.1.0\","
           << "\"abi_profile\":\"linux-x86_64-allocate10-v1\","
           << "\"compiler\":" << quote(__VERSION__) << ','
           << "\"required_exports\":6,\"allocation_interior\":[4,4],"
           << "\"callback_count\":0,\"shutdown_completed\":true,"
           << "\"snapshot_verified\":false,\"prepare_game_data_calls\":0,"
           << "\"physics_steps_verified\":0}\n";
    output.close();
    require(static_cast<bool>(output), "cannot finish report");
    std::cerr << "Initialized and shut down; no snapshot or physics step verified\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "sim-init: " << error.what() << '\n';
    return 2;
}
