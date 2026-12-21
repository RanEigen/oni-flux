#include "native_support.hpp"

using namespace oni::native;

namespace {
using Bytes = std::vector<unsigned char>;
constexpr std::size_t max_payload = 64 * 1024 * 1024;
constexpr std::string_view wire_profile =
    "oni-vacuum-publish-v1;le;x86_64;elements=164;cells=16/12/12;"
    "grid=4x4;seed=12345;headless=1;dt=0;region=empty;visibility=16;"
    "snapshot=v15/6x6/origin0;updates=1,0;physics_verified=0";

std::uint32_t word(const unsigned char* data) {
    std::uint32_t value;
    std::memcpy(&value, data, sizeof(value));
    return value;
}

std::map<std::string, std::string> options(int argc, char** argv) {
    constexpr std::array<std::string_view, 9> names{
        "--library", "--expected-sha256", "--build", "--report", "--elements",
        "--elements-sha256", "--diseases", "--diseases-sha256", "--abi-sha256"};
    std::map<std::string, std::string> args;
    for (int i = 1; i < argc; i += 2) {
        const std::string key = argv[i];
        require(std::find(names.begin(), names.end(), key) != names.end(), "unknown argument");
        require(i + 1 < argc && args.emplace(key, argv[i + 1]).second, "missing or duplicate argument");
    }
    require(args.size() == names.size(),
        "usage: oni-sim-replay --library LIB --expected-sha256 HASH --build LABEL --report NEW.json "
        "--elements FILE --elements-sha256 HASH --diseases FILE --diseases-sha256 HASH --abi-sha256 HASH");
    require(!args.at("--build").empty(), "build label must not be empty");
    for (auto key : {"--expected-sha256", "--elements-sha256", "--diseases-sha256", "--abi-sha256"}) {
        auto& hash = args.at(key);
        require(hash.size() == 64 && std::all_of(hash.begin(), hash.end(), [](unsigned char c) {
            return std::isxdigit(c) != 0;
        }), "expected 64 hexadecimal digits for SHA-256");
        std::transform(hash.begin(), hash.end(), hash.begin(), [](unsigned char c) { return std::tolower(c); });
    }
    require(args.at("--abi-sha256") == ONI_ABI_SHA256, "ABI fingerprint mismatch; native calls refused");
    return args;
}

Bytes vacuum_world(const Bytes& elements) {
    const auto count = word(elements.data());
    require(count > 0 && count <= 65535 && count <= (elements.size() - 4) / 164,
            "invalid element table count or truncated records");
    int vacuum = -1;
    for (std::uint32_t i = 0; i < count; ++i) {
        if (word(elements.data() + 4 + i * 164) == 758759285u) {
            require(vacuum == -1, "duplicate vacuum element");
            vacuum = static_cast<int>(i);
        }
    }
    require(vacuum >= 0, "vacuum element missing");
    Bytes result;
    for (auto value : {std::uint32_t{4}, std::uint32_t{4}, std::uint32_t{12345}}) {
        const auto* bytes = reinterpret_cast<const unsigned char*>(&value);
        result.insert(result.end(), bytes, bytes + sizeof(value));
    }
    result.insert(result.end(), {0, 1}); // radiation disabled; headless enabled
    for (unsigned int group = 0; group < 3; ++group) {
        const auto stride = group == 0 ? 16u : 12u;
        for (int cell = 0; cell < 16; ++cell) {
            Bytes record(stride);
            if (group != 1) {
                record[0] = static_cast<unsigned char>(vacuum & 255);
                record[1] = static_cast<unsigned char>(vacuum >> 8);
                if (group == 0) record[3] = 255;
            } else record[0] = 255; // no disease
            result.insert(result.end(), record.begin(), record.end());
        }
    }
    require(result.size() == 654, "invalid generated grid payload");
    return result;
}

Bytes snapshot(BeginSave begin, EndSave end) {
    int size = 0;
    const auto* data = static_cast<const unsigned char*>(begin(&size, 0, 0));
    struct EndSnapshot { EndSave end; ~EndSnapshot() { end(); } } guard{end};
    require(data != nullptr && size == 29 + 36 * 6 * 6, "invalid snapshot pointer or size");
    Bytes copy(data, data + size);
    require(std::memcmp(copy.data(), "SIMSAVE\0", 8) == 0 && word(copy.data() + 8) == 15 &&
            word(copy.data() + 12) == 6 && word(copy.data() + 16) == 6 &&
            word(copy.data() + 20) == 0 && word(copy.data() + 24) == 0,
            "snapshot header disagrees with the validated wire profile");
    return copy;
}
} // namespace

int main(int argc, char** argv) try {
    const auto args = options(argc, argv);
    const auto path = std::filesystem::canonical(args.at("--library"));
    require(!std::filesystem::exists(args.at("--report")), "report already exists");
    const auto binary = read_library(path);
    check_elf(binary);
    const auto library_hash = sha256(binary);
    require(library_hash == args.at("--expected-sha256"), "library SHA-256 mismatch; native calls refused");
    const auto elements = read_blob(args.at("--elements"), 4, max_payload);
    const auto diseases = read_blob(args.at("--diseases"), 4, max_payload);
    const auto elements_hash = sha256(elements);
    const auto diseases_hash = sha256(diseases);
    require(elements_hash == args.at("--elements-sha256"), "elements SHA-256 mismatch; native calls refused");
    require(diseases_hash == args.at("--diseases-sha256"), "diseases SHA-256 mismatch; native calls refused");
    require(word(diseases.data()) <= 255, "invalid disease table count");
    const auto world = vacuum_world(elements); // Validate all files before dlopen.
    const Bytes start(4), frame(28), visibility(16);
    Library library(path);
    const auto initialize = library.bind<Initialize>("SIM_Initialize");
    const auto shutdown = library.bind<Shutdown>("SIM_Shutdown");
    const auto message = library.bind<Message>("SIM_HandleMessage");
    const auto begin = library.bind<BeginSave>("SIM_BeginSave");
    const auto end = library.bind<EndSave>("SIM_EndSave");
    require(sha256(read_library(path)) == library_hash, "library changed during loading");
    auto check_callback = [] { require(callback_count.load() == 0, "native callback reported during replay"); };
    auto send = [&](int id, const Bytes& data) {
        auto* value = message(id, static_cast<int>(data.size()), data.data());
        check_callback();
        return value;
    };
    Bytes first;
    std::array<std::int32_t, 2> processed{};
    {
        Session session(initialize, shutdown);
        check_callback();
        send(1108437482, elements);
        send(825301935, diseases);
        send(2062421945, world);
        first = snapshot(begin, end);
        const auto second = snapshot(begin, end);
        if (first != second) {
            const auto mismatch = std::mismatch(first.begin(), first.end(), second.begin());
            throw std::runtime_error("snapshot changed at byte " + std::to_string(mismatch.first - first.begin()));
        }
        check_callback();
        require(send(-931446686, start) != nullptr, "Start returned null");
        send(-775326397, frame);
        for (auto& count : processed) {
            auto* update = send(1078620451, visibility);
            require(update != nullptr, "PrepareGameData returned null");
            std::memcpy(&count, update, sizeof(count));
        }
        require(processed == std::array<std::int32_t, 2>{1, 0}, "unexpected published frame counters");
    }
    check_callback();
    require(sha256(read_library(path)) == library_hash, "library changed during replay");
    std::ofstream report(args.at("--report"), std::ios::out | std::ios::noreplace);
    require(static_cast<bool>(report), "cannot create new report");
    report << "{\"format\":\"oni-sim-replay-v1\",\"status\":\"publication-verified\","
           << "\"case\":\"synthetic-vacuum-zero-time-empty-regions\","
           << "\"build_label\":" << quote(args.at("--build")) << ",\"build_label_source\":\"caller\","
           << "\"library_sha256\":" << quote(library_hash) << ','
           << "\"elements_sha256\":" << quote(elements_hash) << ','
           << "\"diseases_sha256\":" << quote(diseases_hash) << ','
           << "\"grid_payload_sha256\":" << quote(sha256(world)) << ','
           << "\"frame_payload_sha256\":" << quote(sha256(frame)) << ','
           << "\"visibility_sha256\":" << quote(sha256(visibility)) << ','
           << "\"abi_evidence_sha256\":" << quote(ONI_ABI_SHA256) << ','
           << "\"abi_evidence_kind\":" << quote(ONI_ABI_KIND) << ','
           << "\"wire_profile_sha256\":" << quote(sha256(Bytes(wire_profile.begin(), wire_profile.end()))) << ','
           << "\"snapshot_sha256\":" << quote(sha256(first)) << ','
           << "\"snapshots_identical\":true,\"snapshot_reads\":2,\"snapshot_bytes\":" << first.size() << ','
           << "\"prepare_game_data_calls\":2,\"num_frames_processed\":[" << processed[0] << ',' << processed[1] << "],"
           << "\"observed_update_fields\":[\"numFramesProcessed\"],\"events_verified\":false,"
           << "\"physics_steps_verified\":0,\"callback_count\":0,\"shutdown_completed\":true,"
           << "\"loader_version\":\"0.2.0\",\"compiler\":" << quote(__VERSION__) << "}\n";
    report.close();
    require(static_cast<bool>(report), "cannot finish report");
    std::cerr << "Verified static snapshots and zero-time publication; no physics steps verified\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "sim-replay: " << error.what() << '\n';
    return 2;
}
