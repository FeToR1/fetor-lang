#pragma once

#include <cstddef>
#include <stdexcept>
#include <string>
#include <tuple>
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
    String,
    InputLine,
    PrintArg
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
        case TypeKind::InputLine:
            return "InputLine";
        case TypeKind::PrintArg:
            return "PrintArg";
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

    std::vector<std::size_t> arrayRanks;  // int()(,) has ranks {1, 2}.

    const std::string* customName() const {
        return std::get_if<std::string>(&base_);
    }
    const std::vector<Type>& arguments() const { return arguments_; }
    bool isObject() const { return !isArray() && customName(); }
    bool isLibraryType() const {
        const auto* kind = std::get_if<TypeKind>(&base_);
        return kind &&
               (*kind == TypeKind::InputLine || *kind == TypeKind::PrintArg);
    }
    bool isVoid() const { return isScalar(TypeKind::Void); }
    bool isArray() const { return !arrayRanks.empty(); }
    bool isInputLine() const { return isScalar(TypeKind::InputLine); }
    bool isPrintArg() const { return isScalar(TypeKind::PrintArg); }
    bool isBuiltinScalar() const {
        const auto* builtin = std::get_if<TypeKind>(&base_);
        return !isArray() && builtin && *builtin != TypeKind::Undefined &&
               *builtin != TypeKind::Void && !isLibraryType();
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
    // Only for array types: the outermost rank and the type after indexing it.
    std::size_t outerRank() const { return arrayRanks.back(); }
    Type elementType() const {
        auto result = *this;
        result.arrayRanks.pop_back();
        return result;
    }
    bool operator==(const Type& other) const {
        return base_ == other.base_ && arguments_ == other.arguments_ &&
               arrayRanks == other.arrayRanks;
    }
    bool operator!=(const Type& other) const { return !(*this == other); }
    bool operator<(const Type& other) const {
        return std::tie(base_, arguments_, arrayRanks) <
               std::tie(other.base_, other.arguments_, other.arrayRanks);
    }
    std::string toString() const {
        const auto* name = std::get_if<std::string>(&base_);
        std::string result = name ? *name : spelling(std::get<TypeKind>(base_));
        if (!arguments_.empty()) {
            result += '<';
            for (std::size_t i = 0; i < arguments_.size(); ++i) {
                if (i) result += ", ";
                result += arguments_[i].toString();
            }
            result += '>';
        }
        for (const auto rank : arrayRanks)
            result += '(' + std::string(rank - 1, ',') + ')';
        return result;
    }

   private:
    std::variant<TypeKind, std::string> base_ = TypeKind::Undefined;
    std::vector<Type> arguments_;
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
