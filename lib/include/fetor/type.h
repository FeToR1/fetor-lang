#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace fetor {

enum class TypeKind {
    Undefined,  // Internal state; not a type in the source language.
    Custom,
    Bool,
    Byte,
    Int,
    UInt,
    Long,
    ULong,
    Char,
    String
};

struct Type {
    TypeKind kind = TypeKind::Undefined;
    std::string customName;
    std::vector<std::size_t> arrayRanks;  // int()(,) has ranks {1, 2}.

    bool isArray() const { return !arrayRanks.empty(); }
    bool isScalar(TypeKind expected) const {
        return arrayRanks.empty() && kind != TypeKind::Undefined &&
               kind == expected;
    }
    bool isIntegerScalar() const {
        return arrayRanks.empty() &&
               (kind == TypeKind::Byte || kind == TypeKind::Int ||
                kind == TypeKind::UInt || kind == TypeKind::Long ||
                kind == TypeKind::ULong);
    }
    // Only for array types: the outermost rank and the type after indexing it.
    std::size_t outerRank() const { return arrayRanks.back(); }
    Type elementType() const {
        auto result = *this;
        result.arrayRanks.pop_back();
        return result;
    }
    bool operator==(const Type& other) const {
        return kind == other.kind && arrayRanks == other.arrayRanks &&
               (kind != TypeKind::Custom || customName == other.customName);
    }
    bool operator!=(const Type& other) const { return !(*this == other); }
    std::string toString() const {
        std::string result;
        switch (kind) {
            case TypeKind::Undefined:
                result = "<undefined>";
                break;
            case TypeKind::Custom:
                result = customName;
                break;
            case TypeKind::Bool:
                result = "bool";
                break;
            case TypeKind::Byte:
                result = "byte";
                break;
            case TypeKind::Int:
                result = "int";
                break;
            case TypeKind::UInt:
                result = "uint";
                break;
            case TypeKind::Long:
                result = "long";
                break;
            case TypeKind::ULong:
                result = "ulong";
                break;
            case TypeKind::Char:
                result = "char";
                break;
            case TypeKind::String:
                result = "string";
                break;
        }
        for (const auto dimension : arrayRanks)
            result += '(' + std::string(dimension - 1, ',') + ')';
        return result;
    }
};

}  // namespace fetor
