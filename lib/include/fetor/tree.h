#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "fetor/operator.h"
#include "fetor/type.h"

namespace fetor {

struct SourceLocation {
    // Lines start at 1, columns at 0; line 0 means unknown.
    std::size_t line = 0;
    std::size_t column = 0;
};

using LocalId = std::size_t;  // Within a function; parameters use signature order.

struct Program;
struct Function;
struct Block;
struct Declaration;
struct If;
struct Loop;
struct Break;
struct Result;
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

enum class ExpressionKind { Name, Literal, Unary, Binary, CallOrIndex };

struct Expression : Visitable<Expression> {
    Expression(ExpressionKind kind, std::string value, SourceLocation location,
               Operator operatorKind = Operator::None)
        : Visitable(location), kind(kind), value(std::move(value)),
          operatorKind(operatorKind) {}
    ExpressionKind kind;
    std::string value;  // Name, literal spelling or operator spelling for DOT.
    Operator operatorKind;
    TypeKind literalTypeKind = TypeKind::Undefined;  // Set by the frontend for literals.
    std::vector<std::unique_ptr<Expression>> operands;
};

// A block's final expression without ';' completes the enclosing function.
struct Result : Visitable<Result> {
    using Visitable::Visitable;
    std::unique_ptr<Expression> value;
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
