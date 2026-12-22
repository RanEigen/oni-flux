#pragma once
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

namespace oni::native {
static_assert(sizeof(void*) == 8 && sizeof(int) == 4);
static_assert(std::endian::native == std::endian::little);
constexpr std::size_t max_library_size = 128 * 1024 * 1024;

inline void require(bool condition, std::string_view message) {
    if (!condition) throw std::runtime_error(std::string(message));
}

inline std::string quote(std::string_view text) {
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

inline std::string sha256(const std::vector<unsigned char>& bytes) {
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

inline std::vector<unsigned char> read_blob(const std::filesystem::path& path,
                                            std::size_t minimum, std::size_t maximum) {
    const auto size = std::filesystem::file_size(path);
    require(size >= minimum && size <= maximum, "invalid input size");
    std::vector<unsigned char> data(static_cast<std::size_t>(size));
    std::ifstream input(path, std::ios::binary);
    if (!data.empty()) {
        require(static_cast<bool>(input.read(reinterpret_cast<char*>(data.data()), data.size())),
                "cannot read input");
    }
    require(input.peek() == std::char_traits<char>::eof(), "library changed while reading");
    return data;
}

inline std::vector<unsigned char> read_library(const std::filesystem::path& path) {
    return read_blob(path, sizeof(Elf64_Ehdr), max_library_size);
}

inline void check_elf(const std::vector<unsigned char>& bytes) {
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
inline std::atomic<unsigned int> callback_count{0};
inline void callback(int, void*) noexcept { callback_count.fetch_add(1, std::memory_order_relaxed); }

class Session {
    Shutdown shutdown_;
public:
    Session(Initialize initialize, Shutdown shutdown) : shutdown_(shutdown) { initialize(callback); }
    ~Session() { shutdown_(); }
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
};

} // namespace oni::native
