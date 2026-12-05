#pragma once

#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <vector>

#include "fetor/source.h"

namespace fetor::detail {

struct ExpressionInfo {
    struct RValue {};
    struct Variable {
        LocalId id;
    };
    struct Index {};
    struct ArrayCreation {};
    struct Call {
        const Function* signature;
    };

    Type type;
    std::variant<RValue, Variable, Index, ArrayCreation, Call> category =
        RValue{};
    bool assignable() const {
        return std::holds_alternative<Variable>(category) ||
               std::holds_alternative<Index>(category);
    }
};

using ExpressionTypes = std::unordered_map<const Expression*, ExpressionInfo>;
using IntegerConversions = std::unordered_map<const Expression*, Type>;
using DeclarationBindings =
    std::unordered_map<const Declaration*, std::vector<LocalId>>;
using VisibleBindings = std::unordered_map<const Node*, std::vector<LocalId>>;

struct TypeInfo {
    ExpressionTypes expressions;
    IntegerConversions conversions;
    DeclarationBindings declarations;
    VisibleBindings visible;
    std::unordered_map<const Function*, std::vector<LocalId>> parameterIds;
    std::unordered_set<const Function*> invalidFunctions;
};

// Checks all AST nodes, including code that will later be removed from the CFG.
TypeInfo checkTypes(const std::vector<SourceFile>& files,
                    std::vector<AnalysisError>& errors);

}  // namespace fetor::detail
