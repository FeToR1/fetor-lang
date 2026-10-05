#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace fetor {

struct SourceLocation {
    // ANTLR numbers lines from 1 and columns from 0; line 0 means unknown.
    std::size_t line = 0;
    std::size_t column = 0;
};

struct Node {
    std::string kind;  // DOT label: ANTLR rule name, "token" or "operator".
    std::string value;
    std::vector<std::unique_ptr<Node>> children;
    SourceLocation location;  // First token of the construct, or its operator.
    // ANTLR getRuleIndex(); tokens and synthetic operators have no rule.
    std::optional<std::size_t> ruleIndex;
};

}  // namespace fetor
