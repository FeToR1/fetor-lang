#include "target.h"

#include <charconv>
#include <stdexcept>
#include <string_view>

#include "fetor/source.h"

namespace fetor::backend {
namespace {

bool isSigned(const Type& type) {
    return type.isScalar(TypeKind::Int) || type.isScalar(TypeKind::Long);
}

}  // namespace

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
    std::string_view digits = spelling;
    const auto prefix = digits.substr(0, 2);
    const int base = prefix == "0x" || prefix == "0X"   ? 16
                     : prefix == "0b" || prefix == "0B" ? 2
                                                        : 10;
    if (base != 10) digits.remove_prefix(2);
    std::uint64_t value = 0;
    const auto parsed = std::from_chars(
        digits.data(), digits.data() + digits.size(), value, base);
    if (digits.empty() || parsed.ec != std::errc{} ||
        parsed.ptr != digits.data() + digits.size())
        fail("Literal cannot be represented in a 64-bit VM value");
    return value;
}

vm::InputFormat inputFormat(const Type& type) {
    using F = vm::InputFormat;
    if (isSigned(type)) return F::Signed;
    if (type.isScalar(TypeKind::Byte)) return F::Byte;
    if (type.isScalar(TypeKind::Bool)) return F::Boolean;
    if (type.isScalar(TypeKind::Char)) return F::Character;
    if (type.isScalar(TypeKind::String)) return F::Text;
    return F::Unsigned;
}

vm::OutputFormat outputFormat(const Type& type) {
    using F = vm::OutputFormat;
    if (isSigned(type)) return F::Signed;
    if (type.isScalar(TypeKind::Bool)) return F::Boolean;
    if (type.isScalar(TypeKind::Char)) return F::Character;
    if (type.isScalar(TypeKind::String)) return F::Text;
    return F::Unsigned;
}

vm::Comparison comparison(BinaryOperator operation, const Type& type) {
    if (type.isScalar(TypeKind::String))
        return operation == BinaryOperator::Equal
                   ? vm::Comparison::TextEqual
                   : vm::Comparison::TextNotEqual;
    const bool signedValue = isSigned(type);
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
    const bool signedValue = isSigned(type);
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
