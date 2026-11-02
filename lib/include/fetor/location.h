#pragma once

#include <cstddef>
#include <string>

namespace fetor {

struct SourceLocation {
    // Lines start at 1, columns at 0; line 0 means unknown.
    std::size_t line = 0;
    std::size_t column = 0;
};

// Owned debug information; intermediate programs never borrow from the AST.
struct SourceOrigin {
    std::string sourceName;
    SourceLocation location;
};

}  // namespace fetor
