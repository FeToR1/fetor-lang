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

struct LocalBinding {
    LocalId id;
    std::string name;
};

struct LiteralOp {
    std::string spelling;
    LiteralValue value;
};
struct ConvertOp {
    OpPtr value;
};
struct ArrayOp {
    std::vector<OpPtr> dimensions;
};

using UnaryOp = UnaryNode<Op>;
using ChainOp = ChainNode<Op>;

struct IndexOp {
    OpPtr base;
    std::vector<OpPtr> indices;
};

struct FieldOp {
    OpPtr object;
    std::size_t slot;
    std::string name;
};
struct AssignOp {
    using Target = std::variant<LocalBinding, IndexOp, FieldOp>;
    Target target;
    OpPtr value;
};

struct CallOp {
    struct Direct {};
    class Virtual {
       public:
        Virtual(std::size_t slot, OpPtr receiver);
        std::size_t slot() const { return slot_; }
        const Op& receiver() const { return *receiver_; }

       private:
        std::size_t slot_;
        OpPtr receiver_;
    };
    struct GenericExternal {
        Type typeArgument;
    };

    std::string function;
    std::vector<OpPtr> arguments;  // A direct base call includes self first.
    std::variant<Direct, Virtual, GenericExternal> dispatch;
};
struct ObjectOp {
    std::string constructor;
    std::vector<OpPtr> arguments;  // Allocation supplies self.
};

inline CallOp::Virtual::Virtual(std::size_t slot, OpPtr receiver)
    : slot_(slot), receiver_(std::move(receiver)) {
    if (!receiver_)
        throw std::invalid_argument("Virtual call needs a receiver");
}

struct Op {
    using Data =
        std::variant<LocalBinding, LiteralOp, ConvertOp, ArrayOp, UnaryOp,
                     ChainOp, IndexOp, FieldOp, AssignOp, CallOp, ObjectOp>;

    Op(SourceLocation location, Type type, Data data)
        : location(location), type(std::move(type)), data(std::move(data)) {}

    SourceLocation location;
    Type type;  // Result type.
    Data data;
};

template <typename Action>
void forEachOperand(const IndexOp& index, Action&& action) {
    action(*index.base);
    for (const auto& operand : index.indices) action(*operand);
}

template <typename Action>
void forEachOperand(const FieldOp& field, Action&& action) {
    action(*field.object);
}

template <typename Action>
void forEachOperand(const LocalBinding&, Action&&) {}
template <typename Action>
void forEachOperand(const LiteralOp&, Action&&) {}
template <typename Action>
void forEachOperand(const ConvertOp& conversion, Action&& action) {
    action(*conversion.value);
}
template <typename Action>
void forEachOperand(const ArrayOp& array, Action&& action) {
    for (const auto& dimension : array.dimensions) action(*dimension);
}
template <typename Action>
void forEachOperand(const AssignOp& assignment, Action&& action) {
    if (const auto* index = std::get_if<IndexOp>(&assignment.target))
        forEachOperand(*index, action);
    if (const auto* field = std::get_if<FieldOp>(&assignment.target))
        forEachOperand(*field, action);
    action(*assignment.value);
}
template <typename Action>
void forEachOperand(const CallOp& call, Action&& action) {
    if (const auto* target = std::get_if<CallOp::Virtual>(&call.dispatch))
        action(target->receiver());
    for (const auto& argument : call.arguments) action(*argument);
}
template <typename Action>
void forEachOperand(const ObjectOp& object, Action&& action) {
    for (const auto& argument : object.arguments) action(*argument);
}
// Structural order; assignment evaluation handles its right-hand side first.
template <typename Action>
void forEachOperand(const Op& operation, Action&& action) {
    std::visit([&](const auto& node) { forEachOperand(node, action); },
               operation.data);
}

}  // namespace fetor
