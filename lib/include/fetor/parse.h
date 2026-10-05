#pragma once

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

#include "fetor/tree.h"

namespace fetor {

struct ParseError {
    std::size_t line;
    std::size_t column;
    std::string message;
};

struct ParseResult {
    std::unique_ptr<Program> tree;
    std::vector<ParseError> errors;
};

ParseResult parse(const std::string& source);

}  // namespace fetor
