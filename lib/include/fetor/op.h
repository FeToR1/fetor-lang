#pragma once

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "fetor/tree.h"

namespace fetor {

enum class OpKind { Declare, Name, Literal, Unary, Binary, Call, Index };

struct Op {
    Op(OpKind kind, SourceLocation location, std::string value = {},
       Operator operatorKind = Operator::None)
        : kind(kind), location(location), value(std::move(value)),
          operatorKind(operatorKind) {}

    OpKind kind;
    SourceLocation location;
    std::string value;  // Name, literal spelling or operator spelling for DOT.
    Operator operatorKind;
    std::optional<Type> type;  // Value/declaration type; absent for function names.
    std::optional<LocalId> localId;  // Resolved variable; independent of its spelling.
    // Call/Index: callee/base first, then arguments/indices.
    // Other operations preserve AST operand order, including n-ary operators.
    std::vector<std::unique_ptr<Op>> operands;
};

}  // namespace fetor
