#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "fetor/location.h"
#include "fetor/operator.h"
#include "fetor/type.h"

namespace fetor {

using LocalId = std::size_t;  // Opaque variable identity within a function.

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

struct LiteralExpr {
    TypeKind type;
    std::string spelling;
};

struct Parameter {
    std::string name;
    Type type;
    SourceLocation location;
    std::optional<LiteralExpr> defaultValue;
    bool isReceiver = false;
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
using UnaryExpr = UnaryNode<Expression>;
using ChainExpr = ChainNode<Expression>;
struct AssignExpr {
    std::unique_ptr<Expression> target, value;
};
struct ApplyExpr {
    std::unique_ptr<Expression> base;
    std::vector<std::unique_ptr<Expression>> arguments;
    std::optional<Type> typeArgument;
};

using Arguments = std::vector<std::unique_ptr<Expression>>;
struct NewExpr {
    std::optional<Type> type;
    Arguments arguments;
};
struct MemberExpr {
    std::unique_ptr<Expression> object;
    std::string name;
};
struct BaseExpr {
    Arguments arguments;
};

struct Expression : Visitable<Expression> {
    using Data =
        std::variant<NameExpr, LiteralExpr, UnaryExpr, ChainExpr, AssignExpr,
                     ApplyExpr, NewExpr, MemberExpr, BaseExpr>;
    Expression(SourceLocation location, Data data)
        : Visitable(location), data(std::move(data)) {}
    Data data;
};

template <typename Action>
void forEachOperand(const NameExpr&, Action) {}
template <typename Action>
void forEachOperand(const LiteralExpr&, Action) {}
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
void forEachOperand(const MemberExpr& member, Action action) {
    action(*member.object);
}
template <typename Action>
void forEachOperand(const NewExpr& creation, Action action) {
    for (const auto& argument : creation.arguments) action(*argument);
}
template <typename Action>
void forEachOperand(const BaseExpr& base, Action action) {
    for (const auto& argument : base.arguments) action(*argument);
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

struct ExternalFunction {
    std::string library;
    std::string symbol;
    std::optional<std::string> typeParameter;
};

struct Function : Visitable<Function> {
    using Visitable::Visitable;
    std::string name;
    std::vector<Parameter> parameters;
    Type returnType;
    std::optional<ExternalFunction> external;
    std::string displayName;  // Qualified name of a concrete member.
    bool isTypeParameter(const Type& type) const {
        const auto* name = type.customName();
        return external && external->typeParameter && name &&
               *name == *external->typeParameter && !type.isArray() &&
               type.arguments().empty();
    }
    bool isConstructor() const { return returnType.isVoid(); }
    std::unique_ptr<Block> body;  // nullptr means a declaration without a body.
};

struct Field {
    std::string name;
    Type type;
    SourceLocation location;
    bool isPrivate;
};
struct Method {
    std::unique_ptr<Function> function;
    bool isPrivate;
};
struct Constructor {
    SourceLocation location;
    std::vector<Parameter> parameters;
    std::unique_ptr<Expression> baseCall;
    Block body;
};
struct Class {
    std::string name;
    SourceLocation location;
    std::vector<std::string> parameters;
    std::optional<Type> parent;
    std::vector<Field> fields;
    std::vector<Method> methods;
    std::vector<Constructor> constructors;
};

struct Program : Visitable<Program> {
    using Visitable::Visitable;
    std::vector<std::unique_ptr<Function>> functions;
    std::vector<Class> classes;
};

}  // namespace fetor
