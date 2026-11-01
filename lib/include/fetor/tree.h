#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "fetor/operator.h"
#include "fetor/type.h"

namespace fetor {

struct SourceLocation {
    // Lines start at 1, columns at 0; line 0 means unknown.
    std::size_t line = 0;
    std::size_t column = 0;
};

using LocalId = std::size_t;  // Opaque variable identity within a function.

struct Program;
struct Function;
struct Block;
struct Declaration;
struct If;
struct Loop;
struct Break;
struct Result;
struct Print;
struct Expression;

struct Visitor {
    virtual ~Visitor() = default;
    virtual void visit(const Program&) = 0;
    virtual void visit(const Function&) = 0;
    virtual void visit(const Block&) = 0;
    virtual void visit(const Declaration&) = 0;
    virtual void visit(const If&) = 0;
    virtual void visit(const Loop&) = 0;
    virtual void visit(const Break&) = 0;
    virtual void visit(const Result&) = 0;
    virtual void visit(const Print&) = 0;
    virtual void visit(const Expression&) = 0;
};

struct Node {
    explicit Node(SourceLocation location = {}) : location(location) {}
    virtual ~Node() = default;
    virtual void accept(Visitor&) const = 0;
    SourceLocation location;
};

// This one implementation of accept() serves all concrete node types.
template <typename T>
struct Visitable : Node {
    using Node::Node;
    void accept(Visitor& visitor) const override {
        visitor.visit(static_cast<const T&>(*this));
    }
};

struct Parameter {
    std::string name;
    Type type;
    SourceLocation location;
};

struct Block : Visitable<Block> {
    using Visitable::Visitable;
    std::vector<std::unique_ptr<Node>> statements;
};

template <typename T>
struct UnaryNode {
    UnaryOperator operation;
    std::unique_ptr<T> operand;
};

template <typename T>
struct ChainNode {
    BinaryOperator operation;
    std::unique_ptr<T> first, second;
    std::vector<std::unique_ptr<T>> rest;

    template <typename Action>
    void forEachTail(Action action) const {
        action(*second);
        for (const auto& operand : rest) action(*operand);
    }
};

struct NameExpr {
    std::string name;
};
struct LiteralExpr {
    TypeKind type;
    std::string spelling;
};
struct InputExpr {};
using UnaryExpr = UnaryNode<Expression>;
using ChainExpr = ChainNode<Expression>;
struct AssignExpr {
    std::unique_ptr<Expression> target, value;
};
struct ApplyExpr {
    std::unique_ptr<Expression> base;
    std::vector<std::unique_ptr<Expression>> arguments;
};

struct Expression : Visitable<Expression> {
    using Data = std::variant<NameExpr, LiteralExpr, InputExpr, UnaryExpr,
                              ChainExpr, AssignExpr, ApplyExpr>;
    Expression(SourceLocation location, Data data)
        : Visitable(location), data(std::move(data)) {}
    Data data;
};

template <typename Action>
void forEachOperand(const NameExpr&, Action) {}
template <typename Action>
void forEachOperand(const LiteralExpr&, Action) {}
template <typename Action>
void forEachOperand(const InputExpr&, Action) {}
template <typename T, typename Action>
void forEachOperand(const UnaryNode<T>& unary, Action action) {
    action(*unary.operand);
}
template <typename T, typename Action>
void forEachOperand(const ChainNode<T>& chain, Action action) {
    action(*chain.first);
    chain.forEachTail(action);
}
template <typename Action>
void forEachOperand(const AssignExpr& assignment, Action action) {
    action(*assignment.target);
    action(*assignment.value);
}
template <typename Action>
void forEachOperand(const ApplyExpr& apply, Action action) {
    action(*apply.base);
    for (const auto& argument : apply.arguments) action(*argument);
}
template <typename Action>
void forEachOperand(const Expression& expression, Action action) {
    std::visit([&](const auto& node) { forEachOperand(node, action); },
               expression.data);
}

// A block's final expression without ';' completes the enclosing function.
struct Result : Visitable<Result> {
    using Visitable::Visitable;
    std::unique_ptr<Expression> value;
};

struct Print : Visitable<Print> {
    using Visitable::Visitable;
    std::unique_ptr<Expression> value;
    std::unique_ptr<Expression> newline;  // Omitted means true.
};

struct Declaration : Visitable<Declaration> {
    using Visitable::Visitable;
    std::vector<std::string> names;
    Type type;
};

struct If : Visitable<If> {
    using Visitable::Visitable;
    std::unique_ptr<Expression> condition;
    Block thenBody;
    std::optional<Block> elseBody;
};

enum class LoopKind { While, DoWhile, DoUntil };

struct Loop : Visitable<Loop> {
    using Visitable::Visitable;
    LoopKind kind = LoopKind::While;
    std::unique_ptr<Expression> condition;
    Block body;
};

struct Break : Visitable<Break> {
    using Visitable::Visitable;
};

struct Function : Visitable<Function> {
    using Visitable::Visitable;
    std::string name;
    std::vector<Parameter> parameters;
    Type returnType;
    std::unique_ptr<Block> body;  // nullptr means a declaration without a body.
};

struct Program : Visitable<Program> {
    using Visitable::Visitable;
    std::vector<std::unique_ptr<Function>> functions;
};

}  // namespace fetor
