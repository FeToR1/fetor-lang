#pragma once

#include <charconv>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string_view>

#include "fetor/type.h"

namespace fetor {

struct IntegerLiteral {
    TypeKind type;
    std::uint64_t value;
};

// Decimal literals try signed types; hex/binary also try unsigned types.
inline IntegerLiteral parseInteger(std::string_view spelling) {
    const auto prefix = spelling.substr(0, 2);
    const int base = prefix == "0x" || prefix == "0X"   ? 16
                     : prefix == "0b" || prefix == "0B" ? 2
                                                        : 10;
    if (base != 10) spelling.remove_prefix(2);
    std::uint64_t value = 0;
    const auto parsed = std::from_chars(
        spelling.data(), spelling.data() + spelling.size(), value, base);
    if (parsed.ec != std::errc{})
        throw std::invalid_argument("Integer literal exceeds 64 bits");
    const std::string_view suffix{
        parsed.ptr, static_cast<std::size_t>(spelling.data() + spelling.size() -
                                             parsed.ptr)};
    bool isUnsigned = false, isLong = false;
    for (const auto character : suffix) {
        if ((character == 'u' || character == 'U') && !isUnsigned)
            isUnsigned = true;
        else if ((character == 'l' || character == 'L') && !isLong)
            isLong = true;
        else
            throw std::invalid_argument("Invalid integer literal suffix");
    }
    for (const auto kind :
         {TypeKind::Int, TypeKind::UInt, TypeKind::Long, TypeKind::ULong}) {
        const Type type{kind};
        if (isLong && type.integerBits() != 64) continue;
        if (isUnsigned && type.isSignedInteger()) continue;
        if (!isUnsigned && base == 10 && !type.isSignedInteger()) continue;
        const auto maximum =
            std::numeric_limits<std::uint64_t>::max() >>
            (64 - type.integerBits() + (type.isSignedInteger() ? 1 : 0));
        if (value <= maximum) return {kind, value};
    }
    throw std::invalid_argument(
        "Integer literal does not fit its candidate types; use U or UL for an "
        "unsigned value");
}

}  // namespace fetor
