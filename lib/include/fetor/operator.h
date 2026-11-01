#pragma once

#include <stdexcept>

namespace fetor {

enum class UnaryOperator { Positive, Negative, Not, BitNot };
enum class BinaryOperator {
    Or,
    And,
    BitOr,
    BitXor,
    BitAnd,
    Equal,
    NotEqual,
    Less,
    LessEqual,
    Greater,
    GreaterEqual,
    ShiftLeft,
    ShiftRight,
    Add,
    Subtract,
    Multiply,
    Divide,
    FloorDivide,
    Modulo
};

inline bool isComparison(BinaryOperator operation) {
    switch (operation) {
        case BinaryOperator::Equal:
        case BinaryOperator::NotEqual:
        case BinaryOperator::Less:
        case BinaryOperator::LessEqual:
        case BinaryOperator::Greater:
        case BinaryOperator::GreaterEqual:
            return true;
        default:
            return false;
    }
}

inline const char* spelling(UnaryOperator operation) {
    switch (operation) {
        case UnaryOperator::Positive:
            return "+";
        case UnaryOperator::Negative:
            return "-";
        case UnaryOperator::Not:
            return "!";
        case UnaryOperator::BitNot:
            return "~";
    }
    throw std::logic_error("Unexpected operator");
}

inline const char* spelling(BinaryOperator operation) {
    switch (operation) {
        case BinaryOperator::Or:
            return "or";
        case BinaryOperator::And:
            return "and";
        case BinaryOperator::BitOr:
            return "|";
        case BinaryOperator::BitXor:
            return "^";
        case BinaryOperator::BitAnd:
            return "&";
        case BinaryOperator::Equal:
            return "==";
        case BinaryOperator::NotEqual:
            return "!=";
        case BinaryOperator::Less:
            return "<";
        case BinaryOperator::LessEqual:
            return "<=";
        case BinaryOperator::Greater:
            return ">";
        case BinaryOperator::GreaterEqual:
            return ">=";
        case BinaryOperator::ShiftLeft:
            return "<<";
        case BinaryOperator::ShiftRight:
            return ">>";
        case BinaryOperator::Add:
            return "+";
        case BinaryOperator::Subtract:
            return "-";
        case BinaryOperator::Multiply:
            return "*";
        case BinaryOperator::Divide:
            return "/";
        case BinaryOperator::FloorDivide:
            return "//";
        case BinaryOperator::Modulo:
            return "%";
    }
    throw std::logic_error("Unexpected operator");
}

}  // namespace fetor
