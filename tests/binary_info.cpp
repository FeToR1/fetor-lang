#include <iostream>
#include <stdexcept>
#include <string>

#include "debug_info.h"

namespace {
void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
std::vector<unsigned char> fixture() {
    // Actual Assemble output for: [section name=abc] db 0x11.
    const std::string hex =
        "08000000502e54502e54422e0000000000000000000000000000000000000000"
        "0200000001000000000000000000000000000000030000000200000001000000"
        "0000000000000000000000000000000000000000020000000100000000000000"
        "0000000001000100000000000100000000000000000000000100000000000000"
        "0000000001000000110000000003000000616263";
    std::vector<unsigned char> result;
    for (std::size_t i = 0; i < hex.size(); i += 2)
        result.push_back(static_cast<unsigned char>(
            std::stoul(hex.substr(i, 2), nullptr, 16)));
    return result;
}
}  // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 2) {
            const auto info = fetor::inspect::DebugInfo::load(argv[1]);
            require(info.has_value(), "No FETOR debug section");
            for (const auto& function : info->functions)
                std::cout << function.name << ' ' << function.entry << ' '
                          << function.end << '\n';
            std::cout << info->instructions.size() << " instructions\n";
            return 0;
        }
        const auto binary = fixture();
        const auto section = fetor::inspect::readSection(binary, "abc");
        require(section && *section == std::vector<unsigned char>{0x11},
                "Named Portable section was not extracted");
        require(!fetor::inspect::readSection(binary, "fetor_debug"),
                "Missing debug info must remain optional");
        for (std::size_t size = 0; size < binary.size(); ++size) {
            bool rejected = false;
            try {
                fetor::inspect::readSection(
                    {binary.begin(), binary.begin() + size}, "abc");
            } catch (const std::runtime_error&) {
                rejected = true;
            }
            require(rejected, "Truncated Portable container was accepted");
        }
        auto corrupt = binary;
        corrupt[32] = corrupt[33] = corrupt[34] = corrupt[35] = 0xff;
        bool rejected = false;
        try {
            fetor::inspect::readSection(corrupt, "abc");
        } catch (const std::runtime_error&) {
            rejected = true;
        }
        require(rejected, "Corrupt counts must not allocate unbounded records");
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
