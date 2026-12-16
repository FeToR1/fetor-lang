#pragma once

#include <filesystem>
#include <fstream>
#include <sstream>

#include "check.h"

namespace fetor::test {

inline std::string readSource(const char* name) {
    std::ifstream input(std::filesystem::path(FETOR_TEST_ROOT) / name,
                        std::ios::binary);
    require(input.is_open(), std::string("Cannot open ") + name);
    std::ostringstream source;
    source << input.rdbuf();
    require(!input.bad(), std::string("Cannot read ") + name);
    return source.str();
}

}  // namespace fetor::test
