#include "native_support.hpp"
#include "frame_inputs.hpp"
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>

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
    constexpr std::array<std::string_view, 11> names{
        "--library", "--expected-sha256", "--build", "--report", "--elements",
        "--elements-sha256", "--diseases", "--diseases-sha256", "--abi-sha256",
        "--first-frame", "--input-check-sha256"};
    std::map<std::string, std::string> args;
    for (int i = 1; i < argc; i += 2) {
        const std::string key = argv[i];
        require(std::find(names.begin(), names.end(), key) != names.end(), "unknown argument");
        require(i + 1 < argc && args.emplace(key, argv[i + 1]).second, "missing or duplicate argument");
    }
    const bool captured = args.contains("--first-frame");
    require(args.contains("--library") && args.contains("--build") && args.contains("--report") &&
            args.contains("--expected-sha256") && args.contains("--abi-sha256") &&
            (captured ? args.size() == 7 && args.contains("--input-check-sha256")
                      : args.size() == 9 && !args.contains("--input-check-sha256")),
            "expected library, build, report, library and ABI hashes plus either both tables and hashes "
            "or --first-frame DIRECTORY --input-check-sha256 HASH");
    require(!args.at("--build").empty(), "build label must not be empty");
    for (auto key : {"--expected-sha256", "--elements-sha256", "--diseases-sha256", "--abi-sha256",
                     "--input-check-sha256"}) {
        if (!args.contains(key)) continue;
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

// Preserve the original values before the native library sees either buffer.
// Capture uses table indices, whereas SIMSAVE v15 stores 32-bit element IDs.
struct InitialCell {
    std::uint32_t element, temperature, mass;
};

std::vector<InitialCell> initial_cells(const Bytes& cells, const Bytes& elements, std::size_t count) {
    const auto element_count = word(elements.data());
    std::vector<InitialCell> result;
    result.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        const auto* cell = cells.data() + 14 + 16 * i;
        std::uint16_t index;
        std::memcpy(&index, cell, sizeof(index));
        require(index < element_count, "element index outside captured table");
        result.push_back({word(elements.data() + 4 + 164 * index), word(cell + 8), word(cell + 12)});
    }
    return result;
}

std::string difference(unsigned x, unsigned y, std::string_view field,
                       std::uint32_t input, std::uint32_t snapshot) {
    return "{\"x\":" + std::to_string(x) + ",\"y\":" + std::to_string(y)
         + ",\"field\":" + quote(field) + ",\"input_bits\":" + std::to_string(input)
         + ",\"snapshot_bits\":" + std::to_string(snapshot) + "}";
}

// Sum per-cell differences directly: a small change can disappear when two
// large, separately rounded totals are subtracted. Preserve row-major order.
struct MassBalance {
    long double input = 0, snapshot = 0, gain = 0, loss = 0, net = 0;
    std::size_t negative_input = 0, negative_snapshot = 0, nonfinite_snapshot = 0;

    void add(std::uint32_t before, std::uint32_t after) {
        // read_frame_inputs rejects nonfinite input before any native call.
        const long double a = std::bit_cast<float>(before);
        const long double b = std::bit_cast<float>(after);
        input += a;
        negative_input += a < 0;
        if (!std::isfinite(b)) {
            ++nonfinite_snapshot;
            return;
        }
        snapshot += b;
        negative_snapshot += b < 0;
        const long double delta = b - a;
        net += delta;
        if (delta > 0) gain += delta;
        if (delta < 0) loss -= delta;
    }

    std::string json() const {
        std::ostringstream out;
        out.imbue(std::locale::classic());
        out << std::setprecision(std::numeric_limits<long double>::max_digits10)
            << "{\"input\":" << input;
        if (nonfinite_snapshot) {
            out << ",\"snapshot\":null,\"gain\":null,\"loss\":null,\"net\":null";
        } else {
            out << ",\"snapshot\":" << snapshot << ",\"gain\":" << gain
                << ",\"loss\":" << loss << ",\"net\":" << net;
        }
        out << ",\"negative_input\":" << negative_input
            << ",\"negative_snapshot\":" << negative_snapshot
            << ",\"nonfinite_snapshot\":" << nonfinite_snapshot << "}";
        return out.str();
    }
};

std::string compare_initial_grid(const std::vector<InitialCell>& cells, const Bytes& saved,
                                 unsigned width, unsigned height) {
    MassBalance balance;
    std::size_t temperature_changes = 0, mass_changes = 0, changed_cells = 0, element_changes = 0;
    std::string first = "null", first_element = "null";
    for (unsigned y = 0; y < height; ++y) {
        for (unsigned x = 0; x < width; ++x) {
            const auto& source = cells[y * width + x];
            const auto* target = saved.data() + 29 + 16 * ((y + 1) * (width + 2) + x + 1);
            const bool element = source.element != word(target);
            const bool temperature = source.temperature != word(target + 4);
            const bool mass = source.mass != word(target + 8);
            balance.add(source.mass, word(target + 8));
            if (!element && !temperature && !mass) continue;
            if (element && element_changes == 0) {
                first_element = difference(x, y, "element_hash", source.element, word(target));
            }
            if (changed_cells == 0) {
                if (temperature) first = difference(x, y, "temperature", source.temperature, word(target + 4));
                else if (mass) first = difference(x, y, "mass", source.mass, word(target + 8));
                else first = first_element;
            }
            ++changed_cells;
            element_changes += element;
            temperature_changes += temperature;
            mass_changes += mass;
        }
    }
    return "{\"cells\":" + std::to_string(width * height)
         + ",\"changed_cells\":" + std::to_string(changed_cells)
         + ",\"temperature_changes\":" + std::to_string(temperature_changes)
         + ",\"mass_changes\":" + std::to_string(mass_changes)
         + ",\"element_changes\":" + std::to_string(element_changes)
         + ",\"mass_balance\":" + balance.json()
         + ",\"first_element_difference\":" + first_element
         + ",\"first_difference\":" + first + "}";
}

Bytes snapshot(BeginSave begin, EndSave end, unsigned width, unsigned height) {
    int size = 0;
    const auto* data = static_cast<const unsigned char*>(begin(&size, 0, 0));
    struct EndSnapshot { EndSave end; ~EndSnapshot() { end(); } } guard{end};
    require(data != nullptr && size == static_cast<int>(29 + 36 * width * height), "invalid snapshot pointer or size");
    Bytes copy(data, data + size);
    require(std::memcmp(copy.data(), "SIMSAVE\0", 8) == 0 && word(copy.data() + 8) == 15 &&
            word(copy.data() + 12) == width && word(copy.data() + 16) == height &&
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
    const bool captured = args.contains("--first-frame");
    FrameInputs input;
    if (captured) {
        input = read_frame_inputs(args.at("--first-frame"), true);
        require(sha256(Bytes(input.report.begin(), input.report.end())) == args.at("--input-check-sha256"),
                "input check SHA-256 mismatch; native calls refused");
    } else {
        auto& files = input.files;
        files["elements"] = read_blob(args.at("--elements"), 4, max_payload);
        files["diseases"] = read_blob(args.at("--diseases"), 4, max_payload);
        require(sha256(files.at("elements")) == args.at("--elements-sha256"), "elements SHA-256 mismatch");
        require(sha256(files.at("diseases")) == args.at("--diseases-sha256"), "diseases SHA-256 mismatch");
        require(word(files.at("diseases").data()) <= 255, "invalid disease table count");
        files["cells"] = vacuum_world(files.at("elements"));
        files["start"].resize(4);
        files["frame"].resize(28);
        files["visibility"].resize(16);
    }
    const auto& elements = input.files.at("elements");
    const auto& diseases = input.files.at("diseases");
    const auto& world = input.files.at("cells");
    const auto& start = input.files.at("start");
    const auto& frame = input.files.at("frame");
    const auto& visibility = input.files.at("visibility");
    const auto width = word(world.data()) + 2;
    const auto height = word(world.data() + 4) + 2;
    Library library(path);
    const auto initialize = library.bind<Initialize>("SIM_Initialize");
    const auto shutdown = library.bind<Shutdown>("SIM_Shutdown");
    const auto message = library.bind<Message>("SIM_HandleMessage");
    const auto begin = library.bind<BeginSave>("SIM_BeginSave");
    const auto end = library.bind<EndSave>("SIM_EndSave");
    require(sha256(read_library(path)) == library_hash, "library changed during loading");
    auto check_callback = [] { require(callback_count.load() == 0, "native callback reported during replay"); };
    const auto messages = std::find(input.batch.begin(), input.batch.end(), true) != input.batch.end()
        ? library.bind<Messages>("SIM_HandleMessages") : nullptr;
    auto send = [&](int slot, int id, const Bytes& data) {
        const auto length = static_cast<int>(data.size());
        const auto* payload = data.empty() ? nullptr : data.data();
        auto* value = input.batch[slot] ? messages(id, length, 1, payload) : message(id, length, payload);
        check_callback();
        return value;
    };
    Bytes first;
    std::string initial_grid;
    std::vector<InitialCell> original_cells;
    if (captured) original_cells = initial_cells(world, elements, (width - 2) * (height - 2));
    std::array<std::int32_t, 2> processed{};
    {
        Session session(initialize, shutdown);
        check_callback();
        send(0, 1108437482, elements);
        send(1, 825301935, diseases);
        send(2, 2062421945, world);
        first = snapshot(begin, end, width, height);
        const auto second = snapshot(begin, end, width, height);
        if (first != second) {
            const auto mismatch = std::mismatch(first.begin(), first.end(), second.begin());
            throw std::runtime_error("snapshot changed at byte " + std::to_string(mismatch.first - first.begin()));
        }
        check_callback();
        if (captured) initial_grid = compare_initial_grid(original_cells, first, width - 2, height - 2);
        require(send(3, -931446686, start) != nullptr, "Start returned null");
        send(4, -775326397, frame);
        for (int i = 0; i < (captured ? 1 : 2); ++i) {
            auto& count = processed[i];
            auto* update = send(5, 1078620451, visibility);
            require(update != nullptr, "PrepareGameData returned null");
            std::memcpy(&count, update, sizeof(count));
        }
        if (captured) require(processed[0] >= 0, "negative frame counter");
        else require(processed == std::array<std::int32_t, 2>{1, 0}, "unexpected published frame counters");
    }
    check_callback();
    require(sha256(read_library(path)) == library_hash, "library changed during replay");
    std::ofstream report(args.at("--report"), std::ios::out | std::ios::noreplace);
    require(static_cast<bool>(report), "cannot create new report");
    if (captured) {
        report << "{\"format\":\"oni-first-frame-observation-v1\",\"status\":\"observed\","
               << "\"build_label\":" << quote(args.at("--build")) << ','
               << "\"library_sha256\":" << quote(library_hash) << ','
               << "\"abi_evidence_sha256\":" << quote(ONI_ABI_SHA256) << ','
               << "\"abi_evidence_kind\":" << quote(ONI_ABI_KIND) << ','
               << "\"input_check_sha256\":" << quote(args.at("--input-check-sha256")) << ','
               << "\"pre_start_snapshot_sha256\":" << quote(sha256(first)) << ','
               << "\"initial_grid\":" << initial_grid << ','
               << "\"snapshot_reads\":2,\"prepare_game_data_calls\":1,\"num_frames_processed\":["
               << processed[0] << "],\"events_verified\":false,\"physics_steps_verified\":0,"
               << "\"shutdown_completed\":true,\"compiler\":" << quote(__VERSION__) << "}\n";
    } else {
        report << "{\"format\":\"oni-sim-replay-v1\",\"status\":\"publication-verified\","
               << "\"case\":\"synthetic-vacuum-zero-time-empty-regions\","
               << "\"build_label\":" << quote(args.at("--build")) << ",\"build_label_source\":\"caller\","
               << "\"library_sha256\":" << quote(library_hash) << ','
               << "\"elements_sha256\":" << quote(sha256(elements)) << ','
               << "\"diseases_sha256\":" << quote(sha256(diseases)) << ','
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
    }
    report.close();
    require(static_cast<bool>(report), "cannot finish report");
    std::cerr << "Observed publication; no physics steps verified\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "sim-replay: " << error.what() << '\n';
    return 2;
}
