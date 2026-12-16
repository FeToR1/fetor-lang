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
    Void,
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
        case TypeKind::Void:
            return "void";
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
    explicit Type(std::string name, std::vector<Type> arguments = {})
        : base_(std::move(name)), arguments_(std::move(arguments)) {
        if (std::get<std::string>(base_).empty())
            throw std::invalid_argument("A custom type needs a name");
    }

    // Ranks are ordered from the innermost layer to the outermost layer.
    const std::vector<std::size_t>& arrayRanks() const { return arrayRanks_; }
    Type withOuterArrays(const std::vector<std::size_t>& ranks) const;
    Type baseType() const {
        return customName() ? Type{*customName(), arguments_}
                            : Type{std::get<TypeKind>(base_)};
    }

    const std::string* customName() const {
        return std::get_if<std::string>(&base_);
    }
    const std::vector<Type>& arguments() const { return arguments_; }
    bool isObject() const { return !isArray() && customName(); }
    bool isVoid() const { return isScalar(TypeKind::Void); }
    bool isArray() const { return !arrayRanks_.empty(); }
    bool isBuiltinScalar() const {
        const auto* builtin = std::get_if<TypeKind>(&base_);
        return !isArray() && builtin && *builtin != TypeKind::Undefined &&
               *builtin != TypeKind::Void;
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
    unsigned integerBits() const {
        if (isScalar(TypeKind::Byte)) return 8;
        if (isScalar(TypeKind::Int) || isScalar(TypeKind::UInt)) return 32;
        if (isScalar(TypeKind::Long) || isScalar(TypeKind::ULong)) return 64;
        return 0;
    }
    bool isSignedInteger() const {
        return isScalar(TypeKind::Int) || isScalar(TypeKind::Long);
    }
    std::size_t outerRank() const;
    Type elementType() const;
    bool operator==(const Type& other) const;
    bool operator!=(const Type& other) const { return !(*this == other); }
    bool operator<(const Type& other) const;
    std::string toString() const;

   private:
    std::variant<TypeKind, std::string> base_ = TypeKind::Undefined;
    std::vector<Type> arguments_;
    std::vector<std::size_t> arrayRanks_;
};

inline Type promotedInteger(const Type& type) {
    return type.isScalar(TypeKind::Byte) ? Type{TypeKind::Int} : type;
}

// Usual arithmetic conversions for our fixed 32/64-bit integer types.
inline Type commonInteger(const Type& left, const Type& right) {
    for (const auto kind : {TypeKind::ULong, TypeKind::Long, TypeKind::UInt})
        if (left.isScalar(kind) || right.isScalar(kind)) return Type{kind};
    return Type{TypeKind::Int};
}

}  // namespace fetor
