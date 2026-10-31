#pragma once

#include <cstddef>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace fetor {

// Builtins and the internal unknown state; custom types carry a name instead.
enum class TypeKind {
    Undefined,
    Bool,
    Byte,
    Int,
    UInt,
    Long,
    ULong,
    Char,
    String
};

inline const char* spelling(TypeKind kind) {
    switch (kind) {
        case TypeKind::Undefined:
            return "<undefined>";
        case TypeKind::Bool:
            return "bool";
        case TypeKind::Byte:
            return "byte";
        case TypeKind::Int:
            return "int";
        case TypeKind::UInt:
            return "uint";
        case TypeKind::Long:
            return "long";
        case TypeKind::ULong:
            return "ulong";
        case TypeKind::Char:
            return "char";
        case TypeKind::String:
            return "string";
    }
    throw std::logic_error("Unexpected builtin type");
}

class Type {
   public:
    Type() = default;
    explicit Type(TypeKind builtin) : base_(builtin) {}
    explicit Type(std::string name) : base_(std::move(name)) {
        if (std::get<std::string>(base_).empty())
            throw std::invalid_argument("A custom type needs a name");
    }

    std::vector<std::size_t> arrayRanks;  // int()(,) has ranks {1, 2}.

    bool isArray() const { return !arrayRanks.empty(); }
    bool isBuiltinScalar() const {
        const auto* builtin = std::get_if<TypeKind>(&base_);
        return !isArray() && builtin && *builtin != TypeKind::Undefined;
    }
    bool isScalar(TypeKind expected) const {
        const auto* builtin = std::get_if<TypeKind>(&base_);
        return !isArray() && builtin && expected != TypeKind::Undefined &&
               *builtin == expected;
    }
    bool isIntegerScalar() const {
        const auto* builtin = std::get_if<TypeKind>(&base_);
        return !isArray() && builtin &&
               (*builtin == TypeKind::Byte || *builtin == TypeKind::Int ||
                *builtin == TypeKind::UInt || *builtin == TypeKind::Long ||
                *builtin == TypeKind::ULong);
    }
    // Only for array types: the outermost rank and the type after indexing it.
    std::size_t outerRank() const { return arrayRanks.back(); }
    Type elementType() const {
        auto result = *this;
        result.arrayRanks.pop_back();
        return result;
    }
    bool operator==(const Type& other) const {
        return base_ == other.base_ && arrayRanks == other.arrayRanks;
    }
    bool operator!=(const Type& other) const { return !(*this == other); }
    std::string toString() const {
        const auto* name = std::get_if<std::string>(&base_);
        std::string result = name ? *name : spelling(std::get<TypeKind>(base_));
        for (const auto rank : arrayRanks)
            result += '(' + std::string(rank - 1, ',') + ')';
        return result;
    }

   private:
    std::variant<TypeKind, std::string> base_ = TypeKind::Undefined;
};

}  // namespace fetor
