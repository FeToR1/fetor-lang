#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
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

using LiteralValue =
    std::variant<bool, std::uint64_t, std::uint32_t, std::string>;

struct LiteralExpr {
    TypeKind type;
    std::string spelling;
    LiteralValue value;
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
    UnaryNode(UnaryOperator operation, std::unique_ptr<T> operand)
        : operation(operation), operand(std::move(operand)) {
        if (!this->operand)
            throw std::invalid_argument("Unary operation needs an operand");
    }

    UnaryOperator operation;
    std::unique_ptr<T> operand;
};

template <typename T>
struct ChainNode {
    ChainNode(BinaryOperator operation, std::unique_ptr<T> first,
              std::unique_ptr<T> second, std::vector<std::unique_ptr<T>> rest)
        : operation(operation),
          first(std::move(first)),
          second(std::move(second)),
          rest(std::move(rest)) {
        if (!this->first || !this->second)
            throw std::invalid_argument("Binary operation needs two operands");
    }

    BinaryOperator operation;
    std::unique_ptr<T> first, second;
    std::vector<std::unique_ptr<T>> rest;

    template <typename Action>
    void forEachTail(Action&& action) const {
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
    AssignExpr(std::unique_ptr<Expression> target,
               std::unique_ptr<Expression> value)
        : target(std::move(target)), value(std::move(value)) {
        if (!this->target || !this->value)
            throw std::invalid_argument(
                "Assignment needs a target and a value");
    }
    std::unique_ptr<Expression> target, value;
};
struct ApplyExpr {
    ApplyExpr(std::unique_ptr<Expression> base,
              std::vector<std::unique_ptr<Expression>> arguments,
              std::optional<Type> typeArgument)
        : base(std::move(base)),
          arguments(std::move(arguments)),
          typeArgument(std::move(typeArgument)) {
        if (!this->base)
            throw std::invalid_argument("Application needs a base expression");
    }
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
    MemberExpr(std::unique_ptr<Expression> object, std::string name)
        : object(std::move(object)), name(std::move(name)) {
        if (!this->object || this->name.empty())
            throw std::invalid_argument(
                "Member access needs an object and a name");
    }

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

namespace detail {

template <typename Child, typename Action>
void visitOperand(const std::unique_ptr<Child>& operand, Action& action) {
    const Child* child = operand.get();
    action(child);
}

}  // namespace detail

// Validation uses the same operand order as the regular walk, including nulls.
template <typename Action>
void forEachOperandPointer(const NameExpr&, Action&&) {}
template <typename Action>
void forEachOperandPointer(const LiteralExpr&, Action&&) {}
template <typename T, typename Action>
void forEachOperandPointer(const UnaryNode<T>& unary, Action&& action) {
    detail::visitOperand(unary.operand, action);
}
template <typename T, typename Action>
void forEachOperandPointer(const ChainNode<T>& chain, Action&& action) {
    detail::visitOperand(chain.first, action);
    detail::visitOperand(chain.second, action);
    for (const auto& operand : chain.rest)
        detail::visitOperand(operand, action);
}
template <typename Action>
void forEachOperandPointer(const AssignExpr& assignment, Action&& action) {
    detail::visitOperand(assignment.target, action);
    detail::visitOperand(assignment.value, action);
}
template <typename Action>
void forEachOperandPointer(const ApplyExpr& apply, Action&& action) {
    detail::visitOperand(apply.base, action);
    for (const auto& argument : apply.arguments)
        detail::visitOperand(argument, action);
}
template <typename Action>
void forEachOperandPointer(const MemberExpr& member, Action&& action) {
    detail::visitOperand(member.object, action);
}
template <typename Action>
void forEachOperandPointer(const NewExpr& creation, Action&& action) {
    for (const auto& argument : creation.arguments)
        detail::visitOperand(argument, action);
}
template <typename Action>
void forEachOperandPointer(const BaseExpr& base, Action&& action) {
    for (const auto& argument : base.arguments)
        detail::visitOperand(argument, action);
}
template <typename Action>
void forEachOperandPointer(const Expression& expression, Action&& action) {
    std::visit([&](const auto& node) { forEachOperandPointer(node, action); },
               expression.data);
}

template <typename OperandNode, typename Action>
auto forEachOperand(const OperandNode& node, Action&& action)
    -> decltype(forEachOperandPointer(node, action), void()) {
    forEachOperandPointer(node, [&](const auto* operand) { action(*operand); });
}

// A block's final expression without ';' completes the enclosing function.
struct Result : Visitable<Result> {
    Result(SourceLocation location, std::unique_ptr<Expression> value)
        : Visitable(location), value(std::move(value)) {
        if (!this->value) throw std::invalid_argument("Result needs a value");
    }
    const std::unique_ptr<Expression> value;
};

struct Declaration : Visitable<Declaration> {
    Declaration(SourceLocation location, std::vector<std::string> names,
                Type type)
        : Visitable(location), names(std::move(names)), type(std::move(type)) {
        if (this->names.empty() || this->type == Type{} || this->type.isVoid())
            throw std::invalid_argument(
                "Declaration needs names and a value type");
    }
    const std::vector<std::string> names;
    const Type type;
};

struct If : Visitable<If> {
    If(SourceLocation location, std::unique_ptr<Expression> condition,
       Block thenBody, std::optional<Block> elseBody)
        : Visitable(location),
          condition(std::move(condition)),
          thenBody(std::move(thenBody)),
          elseBody(std::move(elseBody)) {
        if (!this->condition)
            throw std::invalid_argument("If needs a condition");
    }
    const std::unique_ptr<Expression> condition;
    const Block thenBody;
    const std::optional<Block> elseBody;
};

enum class LoopKind { While, DoWhile, DoUntil };

struct Loop : Visitable<Loop> {
    Loop(SourceLocation location, LoopKind kind,
         std::unique_ptr<Expression> condition, Block body)
        : Visitable(location),
          kind(kind),
          condition(std::move(condition)),
          body(std::move(body)) {
        if (!this->condition)
            throw std::invalid_argument("Loop needs a condition");
    }
    const LoopKind kind;
    const std::unique_ptr<Expression> condition;
    const Block body;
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
    Function(SourceLocation location, std::string name,
             std::vector<Parameter> parameters, Type returnType,
             std::optional<ExternalFunction> external,
             std::unique_ptr<Block> body, std::string displayName = {})
        : Visitable(location),
          name(std::move(name)),
          parameters(std::move(parameters)),
          returnType(std::move(returnType)),
          external(std::move(external)),
          displayName(std::move(displayName)),
          body(std::move(body)) {
        if (this->name.empty() || this->returnType == Type{} ||
            (this->external && this->body))
            throw std::invalid_argument("Invalid function declaration");
    }

    const std::string name;
    const std::vector<Parameter> parameters;
    const Type returnType;
    const std::optional<ExternalFunction> external;
    const std::string displayName;  // Qualified name of a concrete member.
    bool isTypeParameter(const Type& type) const {
        const auto* name = type.customName();
        return external && external->typeParameter && name &&
               *name == *external->typeParameter && !type.isArray() &&
               type.arguments().empty();
    }
    bool isConstructor() const { return returnType.isVoid(); }
    const std::unique_ptr<Block> body;  // nullptr means a declaration without a body.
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
