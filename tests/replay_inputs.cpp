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
    if (kind == "truncated_elements") elements.resize(4);
    std::vector<unsigned char> diseases(kind == "empty_diseases" ? 0 : 4);
    for (const auto& [name, bytes] : {std::pair{"elements.bin", elements}, std::pair{"diseases.bin", diseases}}) {
        std::ofstream file(directory / name, std::ios::binary);
        file.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        if (!file) return 3;
    }
}
