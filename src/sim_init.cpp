#include <openssl/evp.h>
#include <dlfcn.h>
#include <elf.h>
#include <link.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
static_assert(sizeof(void*) == 8 && sizeof(int) == 4);
static_assert(std::endian::native == std::endian::little);
constexpr std::size_t max_library_size = 128 * 1024 * 1024;

void require(bool condition, std::string_view message) {
    if (!condition) throw std::runtime_error(std::string(message));
}

std::string quote(std::string_view text) {
    std::string result = "\"";
    constexpr char hex[] = "0123456789abcdef";
    for (unsigned char ch : text) {
        if (ch == '"' || ch == '\\') {
            result += '\\';
            result += static_cast<char>(ch);
        } else if (ch < 32) {
            result += "\\u00";
            result += hex[ch >> 4];
            result += hex[ch & 15];
        } else result += static_cast<char>(ch);
    }
    return result + '"';
}

std::string sha256(const std::vector<unsigned char>& bytes) {
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int size = 0;
    require(EVP_Digest(bytes.data(), bytes.size(), digest.data(), &size,
                       EVP_sha256(), nullptr) == 1 && size == 32, "SHA-256 failed");
    constexpr char hex[] = "0123456789abcdef";
    std::string result;
    for (unsigned int i = 0; i < size; ++i) {
        result += hex[digest[i] >> 4];
        result += hex[digest[i] & 15];
    }
    return result;
}

std::vector<unsigned char> read_library(const std::filesystem::path& path) {
    const auto size = std::filesystem::file_size(path);
    require(size >= sizeof(Elf64_Ehdr) && size <= max_library_size, "invalid library size");
    std::vector<unsigned char> data(static_cast<std::size_t>(size));
    std::ifstream input(path, std::ios::binary);
    require(static_cast<bool>(input.read(reinterpret_cast<char*>(data.data()), data.size())),
            "cannot read library");
    require(input.peek() == std::char_traits<char>::eof(), "library changed while reading");
    return data;
}

void check_elf(const std::vector<unsigned char>& bytes) {
    Elf64_Ehdr header{};
    std::memcpy(&header, bytes.data(), sizeof(header));
    require(std::memcmp(header.e_ident, ELFMAG, SELFMAG) == 0, "expected ELF, not a Windows DLL");
    require(header.e_ident[EI_CLASS] == ELFCLASS64 && header.e_ident[EI_DATA] == ELFDATA2LSB &&
            header.e_ident[EI_VERSION] == EV_CURRENT && header.e_version == EV_CURRENT &&
            header.e_machine == EM_X86_64 && header.e_type == ET_DYN,
            "unsupported ELF ABI: expected little-endian x86_64 shared object");
}

class Library {
    void* handle_;
public:
    explicit Library(const std::filesystem::path& path)
        : handle_(dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL)) {
        if (!handle_) throw std::runtime_error(std::string("dlopen: ") + dlerror());
    }
    ~Library() { dlclose(handle_); }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;

    template<class Function> Function bind(const char* name) const {
        dlerror();
        auto* address = dlsym(handle_, name);
        require(address != nullptr && dlerror() == nullptr, std::string("missing export: ") + name);
        link_map* selected = nullptr;
        require(dlinfo(handle_, RTLD_DI_LINKMAP, &selected) == 0, "cannot identify loaded library");
        Dl_info info{};
        void* owner = nullptr;
        require(dladdr1(address, &info, &owner, RTLD_DL_LINKMAP) != 0 && owner == selected,
                std::string("export belongs to dependency: ") + name);
        return reinterpret_cast<Function>(address);
    }
};

// C exports and 10-byte AllocateCells wire record; not a full GameDataUpdate layout.
// See docs/simdll-init.md for fixed reference versions and observed limitations.
using Callback = void (*)(int, void*);
using Initialize = void (*)(Callback);
using Shutdown = void (*)();
using Message = void* (*)(int, int, const unsigned char*);
using Messages = void* (*)(int, int, int, const unsigned char*);
using BeginSave = void* (*)(int*, int, int);
using EndSave = void (*)();
std::atomic<unsigned int> callback_count{0};
void callback(int, void*) noexcept { callback_count.fetch_add(1, std::memory_order_relaxed); }

class Session {
    Shutdown shutdown_;
public:
    Session(Initialize initialize, Shutdown shutdown) : shutdown_(shutdown) { initialize(callback); }
    ~Session() { shutdown_(); }
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
};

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
