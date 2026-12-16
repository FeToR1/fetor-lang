#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>

#include "fetor/parse.h"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* bytes,
                                      std::size_t size) {
    if (size > 4096) return 0;
    const auto parsed =
        fetor::parse(std::string(reinterpret_cast<const char*>(bytes), size));
    if (static_cast<bool>(parsed.tree) != parsed.errors.empty()) std::abort();
    return 0;
}

#ifndef FETOR_LIBFUZZER
#include <array>
#include <random>

#include "source_fixture.h"

namespace {

void parseInput(const std::string& input) {
    LLVMFuzzerTestOneInput(reinterpret_cast<const std::uint8_t*>(input.data()),
                           input.size());
}

}  // namespace

int main() {
    constexpr std::array seeds{
        "tests/fixtures/empty.fed",
        "examples/debug/main.fed",
        "tests/fixtures/generic_default_base.fed",
        "examples/debug/arrays.fed",
        "tests/fixtures/literal_defaults.fed",
        "examples/control_flow.fed",
    };
    std::mt19937 random(539);
    for (const auto* path : seeds) {
        const auto seed = fetor::test::readSource(path);
        parseInput(seed);
        for (int attempt = 0; attempt < 160; ++attempt) {
            std::string input(seed);
            for (auto edits = 1 + random() % 6; edits > 0; --edits) {
                const auto at = random() % (input.size() + 1);
                const auto byte = static_cast<char>(random() & 0xff);
                switch (random() % 3) {
                    case 0:
                        input.insert(at, 1, byte);
                        break;
                    case 1:
                        if (at < input.size()) input.erase(at, 1);
                        break;
                    case 2:
                        if (at < input.size()) input[at] = byte;
                        break;
                }
            }
            parseInput(input);
        }
    }
}
#endif
