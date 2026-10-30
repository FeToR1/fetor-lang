#pragma once

#include <memory>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "fetor/tree.h"

namespace fetor {

struct Op;
using OpPtr = std::unique_ptr<Op>;

struct LocalOp {
    LocalId id;
    std::string name;
};

struct LiteralOp {
    std::string spelling;
};

struct DeclareOp {
    std::vector<LocalOp> variables;
};

using UnaryOp = UnaryNode<Op>;
using ChainOp = ChainNode<Op>;

struct IndexOp {
    OpPtr base;
    std::vector<OpPtr> indices;
};

struct AssignOp {
    using Target = std::variant<LocalOp, IndexOp>;
    Target target;
    OpPtr value;
};

struct CallOp {
    std::string function;
    std::vector<OpPtr> arguments;
};

struct Op {
    using Data = std::variant<LocalOp, LiteralOp, DeclareOp, UnaryOp, ChainOp,
                              IndexOp, AssignOp, CallOp>;

    Op(SourceLocation location, Type type, Data data)
        : location(location), type(std::move(type)), data(std::move(data)) {}

    SourceLocation location;
    Type type;  // Result type, or the declared type for DeclareOp.
    Data data;
};

template <typename Action>
void forEachOperand(const IndexOp& index, Action action) {
    action(*index.base);
    for (const auto& operand : index.indices) action(*operand);
}

template <typename Action>
void forEachOperand(const LocalOp&, Action) {}
template <typename Action>
void forEachOperand(const LiteralOp&, Action) {}
template <typename Action>
void forEachOperand(const DeclareOp&, Action) {}
template <typename Action>
void forEachOperand(const AssignOp& assignment, Action action) {
    if (const auto* index = std::get_if<IndexOp>(&assignment.target))
        forEachOperand(*index, action);
    action(*assignment.value);
}
template <typename Action>
void forEachOperand(const CallOp& call, Action action) {
    for (const auto& argument : call.arguments) action(*argument);
}
// Structural order; assignment evaluation handles its right-hand side first.
template <typename Action>
void forEachOperand(const Op& operation, Action action) {
    std::visit([&](const auto& node) { forEachOperand(node, action); },
               operation.data);
}

}  // namespace fetor
