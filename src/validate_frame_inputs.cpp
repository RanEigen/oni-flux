#include "frame_inputs.hpp"
#include "native_support.hpp"

using namespace oni::native;

int main(int argc, char** argv) try {
    require(argc == 3, "usage: oni-validate-frame-inputs DIRECTORY NEW_REPORT.json");
    const std::filesystem::path directory = argv[1], output = argv[2];
    require(!std::filesystem::exists(output), "report already exists");
    const auto inputs = read_frame_inputs(directory, false);
    std::ofstream report(output, std::ios::out | std::ios::noreplace);
    require(static_cast<bool>(report), "cannot create input report");
    report << inputs.report;
    report.close();
    require(static_cast<bool>(report), "cannot finish input report");
    std::cerr << "Checked input structure; no SimDLL loaded or physics verified\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "frame-inputs: " << error.what() << '\n';
    return 2;
}
