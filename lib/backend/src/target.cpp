#include "target.h"

#include <stdexcept>
#include <type_traits>

namespace fetor::backend {
std::string stringDataLabel(const std::string& constantName) {
    return constantName + "_bytes";
}

vm::ConstantValue literalValue(const LiteralOp& literal) {
    return std::visit(
        [](const auto& value) -> vm::ConstantValue {
            if constexpr (std::is_integral_v<std::decay_t<decltype(value)>>)
                return static_cast<std::uint64_t>(value);
            else
                return value;
        },
        literal.value);
}

vm::IntegerFormat integerFormat(const Type& type) {
    if (type.isScalar(TypeKind::Byte)) return vm::IntegerFormat::Byte;
    if (type.isScalar(TypeKind::Int)) return vm::IntegerFormat::Signed32;
    if (type.isScalar(TypeKind::UInt)) return vm::IntegerFormat::Unsigned32;
    throw std::logic_error("Expected an integer narrower than 64 bits");
}

std::uint64_t typeDescriptor(const Type& type) {
    // External ABI: the low byte identifies the scalar, higher bits count
    // array layers. Each array's rank is stored in its runtime header.
    const std::uint64_t depth = type.arrayRanks().size();
    const auto scalar = type.baseType();
    std::uint64_t code = 1;
    for (const auto kind :
         {TypeKind::Long, TypeKind::ULong, TypeKind::Bool, TypeKind::Char,
          TypeKind::String, TypeKind::Int, TypeKind::UInt, TypeKind::Byte}) {
        if (scalar.isScalar(kind)) return (depth << 8) | code;
        ++code;
    }
    throw std::logic_error("Expected a built-in external type argument");
}

vm::Comparison comparison(BinaryOperator operation, const Type& type) {
    if (type.isScalar(TypeKind::String))
        return operation == BinaryOperator::Equal
                   ? vm::Comparison::TextEqual
                   : vm::Comparison::TextNotEqual;
    const bool signedValue = type.isSignedInteger();
    using C = vm::Comparison;
    switch (operation) {
        case BinaryOperator::Equal:
            return C::Equal;
        case BinaryOperator::NotEqual:
            return C::NotEqual;
        case BinaryOperator::Less:
            return signedValue ? C::SignedLess : C::UnsignedLess;
        case BinaryOperator::LessEqual:
            return signedValue ? C::SignedLessEqual : C::UnsignedLessEqual;
        case BinaryOperator::Greater:
            return signedValue ? C::SignedGreater : C::UnsignedGreater;
        case BinaryOperator::GreaterEqual:
            return signedValue ? C::SignedGreaterEqual
                               : C::UnsignedGreaterEqual;
        default:
            throw std::logic_error("Unexpected comparison operator");
    }
}

vm::Arithmetic arithmetic(BinaryOperator operation, const Type& type) {
    const bool signedValue = type.isSignedInteger();
    using A = vm::Arithmetic;
    switch (operation) {
        case BinaryOperator::Add:
            return A::Add;
        case BinaryOperator::Subtract:
            return A::Subtract;
        case BinaryOperator::Multiply:
            return A::Multiply;
        case BinaryOperator::Divide:
            return signedValue ? A::SignedDivide : A::UnsignedDivide;
        case BinaryOperator::FloorDivide:
            return signedValue ? A::SignedFloorDivide : A::UnsignedDivide;
        case BinaryOperator::Modulo:
            return signedValue ? A::SignedRemainder : A::UnsignedRemainder;
        case BinaryOperator::BitAnd:
            return A::BitAnd;
        case BinaryOperator::BitOr:
            return A::BitOr;
        case BinaryOperator::BitXor:
            return A::BitXor;
        case BinaryOperator::ShiftLeft:
            return A::ShiftLeft;
        case BinaryOperator::ShiftRight:
            return signedValue ? A::SignedShiftRight : A::UnsignedShiftRight;
        default:
            throw std::logic_error("Unexpected arithmetic operator");
    }
}

}  // namespace fetor::backend
