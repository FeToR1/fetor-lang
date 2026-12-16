#pragma once

#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <vector>

#include "fetor/cfg.h"

namespace fetor::detail {

struct ExpressionInfo {
    struct RValue {};
    struct Variable {
        LocalId id;
        bool writable = true;
    };
    struct Index {};
    struct ArrayCreation {};
    struct Field {
        std::size_t slot;
    };
    struct Call {
        const Function* signature;
        std::optional<std::size_t> slot;
        std::optional<Type> typeArgument;
    };
    struct ObjectCreation {
        const Function* constructor;
    };
    struct BaseCall {
        const Function* constructor;
        LocalId receiver;
    };

    Type type;
    std::variant<RValue, Variable, Index, ArrayCreation, Field, Call,
                 ObjectCreation, BaseCall>
        category = RValue{};
    bool assignable() const {
        if (const auto* variable = std::get_if<Variable>(&category))
            return variable->writable;
        return std::holds_alternative<Index>(category) ||
               std::holds_alternative<Field>(category);
    }
};

using ExpressionTypes = std::unordered_map<const Expression*, ExpressionInfo>;
using IntegerConversions = std::unordered_map<const Expression*, Type>;
using DeclarationBindings =
    std::unordered_map<const Declaration*, std::vector<LocalId>>;
using VisibleBindings = std::unordered_map<const Node*, std::vector<LocalId>>;

struct FunctionTypes {
    ExpressionTypes expressions;
    IntegerConversions conversions;
    DeclarationBindings declarations;
    VisibleBindings visible;
    std::unordered_map<const Declaration*, Type> localTypes;
    std::vector<LocalId> parameterIds;
};

struct CheckedFunction {
    std::string source;
    // Borrowed from AnalysisResult and its member-function storage.
    const Function* function;
    const Block* body;
    const Expression* baseCall;
    FunctionTypes types;
};

// Checks all AST nodes, including code that will later be removed from the CFG.
std::vector<CheckedFunction> checkTypes(AnalysisResult& analysis);

}  // namespace fetor::detail
