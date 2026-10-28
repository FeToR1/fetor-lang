#pragma once

#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "fetor/source.h"

namespace fetor::detail {

struct ExpressionInfo {
    enum class Category { Value, Variable, Index };
    Type type;
    Category category = Category::Value;
    std::optional<LocalId> localId;
    bool assignable() const { return category != Category::Value; }
};

using ExpressionTypes = std::unordered_map<const Expression*, ExpressionInfo>;
using DeclarationBindings =
    std::unordered_map<const Declaration*, std::vector<LocalId>>;

struct TypeInfo {
    ExpressionTypes expressions;
    DeclarationBindings declarations;
    std::unordered_map<const Function*, std::vector<LocalId>> parameterIds;
    std::unordered_set<const Function*> invalidFunctions;
};

// Checks all AST nodes, including code that will later be removed from the CFG.
TypeInfo checkTypes(const std::vector<SourceFile>& files,
                    std::vector<AnalysisError>& errors);

}  // namespace fetor::detail
