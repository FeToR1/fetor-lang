#include "target.h"

#include <stdexcept>
#include <string_view>

#include "fetor/integer.h"
#include "fetor/source.h"

namespace fetor::backend {
std::optional<bool> booleanLiteral(const Op& operation) {
    if (const auto* value = std::get_if<LiteralOp>(&operation.data);
        value && operation.type.isScalar(TypeKind::Bool))
        return value->spelling == "true";
    return std::nullopt;
}

vm::ConstantValue literalValue(const Op& operation, const std::string& source) {
    const auto& spelling = std::get<LiteralOp>(operation.data).spelling;
    const auto fail = [&](const char* message) {
        throw AnalysisError{source, operation.location, message};
    };
    if (const auto value = booleanLiteral(operation)) return *value;
    if (operation.type.isScalar(TypeKind::Char)) {
        // The frontend guarantees one Unicode code point.
        const auto bytes =
            std::string_view(spelling).substr(1, spelling.size() - 2);
        std::uint32_t codepoint = static_cast<unsigned char>(bytes.front());
        if (bytes.size() > 1) {
            codepoint &= (1u << (7 - bytes.size())) - 1;
            for (std::size_t i = 1; i < bytes.size(); ++i)
                codepoint = (codepoint << 6) |
                            (static_cast<unsigned char>(bytes[i]) & 0x3f);
        }
        return codepoint;
    }
    if (operation.type.isScalar(TypeKind::String)) {
        constexpr std::string_view escapes = "nrt0\\\"";
        constexpr std::string_view values{"\n\r\t\0\\\"", 6};
        std::string bytes;
        for (std::size_t i = 1; i + 1 < spelling.size(); ++i) {
            auto character = spelling[i];
            if (character == '\\') {
                const auto escape = escapes.find(spelling[++i]);
                if (escape == std::string_view::npos)
                    fail("Unsupported string escape");
                character = values[escape];
            }
            bytes.push_back(character);
        }
        return bytes;
    }
    return parseInteger(spelling).value;
}

vm::InputFormat inputFormat(const Type& type) {
    using F = vm::InputFormat;
    if (type.isScalar(TypeKind::Int)) return F::Signed32;
    if (type.isScalar(TypeKind::UInt)) return F::Unsigned32;
    if (type.isSignedInteger()) return F::Signed;
    if (type.isScalar(TypeKind::Byte)) return F::Byte;
    if (type.isScalar(TypeKind::Bool)) return F::Boolean;
    if (type.isScalar(TypeKind::Char)) return F::Character;
    if (type.isScalar(TypeKind::String)) return F::Text;
    return F::Unsigned;
}

vm::IntegerFormat integerFormat(const Type& type) {
    if (type.isScalar(TypeKind::Byte)) return vm::IntegerFormat::Byte;
    if (type.isScalar(TypeKind::Int)) return vm::IntegerFormat::Signed32;
    if (type.isScalar(TypeKind::UInt)) return vm::IntegerFormat::Unsigned32;
    throw std::logic_error("Expected an integer narrower than 64 bits");
}

std::uint64_t printDescriptor(Type type) {
    // Shared with vm/libfed.asm: one byte for scalar format, then array depth.
    const std::uint64_t depth = type.arrayRanks.size();
    type.arrayRanks.clear();
    std::uint64_t format = 2;  // Unsigned integer
    if (type.isSignedInteger()) format = 1;
    if (type.isScalar(TypeKind::Bool)) format = 3;
    if (type.isScalar(TypeKind::Char)) format = 4;
    if (type.isScalar(TypeKind::String)) format = 5;
    return (depth << 8) | format;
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
