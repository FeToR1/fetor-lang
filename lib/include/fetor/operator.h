#pragma once

namespace fetor {

// Language operators shared by the AST and operation trees.
enum class Operator {
    None,
    Positive, Negative, Not, BitNot,
    Assign, Or, And, BitOr, BitXor, BitAnd,
    Equal, NotEqual, Less, LessEqual, Greater, GreaterEqual,
    ShiftLeft, ShiftRight, Add, Subtract, Multiply, Divide, FloorDivide, Modulo
};

}  // namespace fetor
