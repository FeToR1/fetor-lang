#pragma once

#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <string>
#include <variant>
#include <vector>

namespace fetor::vm {

inline constexpr std::uint32_t bankSize = 0x10000;
inline constexpr std::uint32_t frameHeaderSize = 8;

struct FrameSlot {
    std::int32_t offset;
};
struct ConstantRef {
    std::string name;
};
using Operand = std::variant<FrameSlot, ConstantRef>;

struct SetFP {
    std::uint32_t address;
};
struct Initialize {};
enum class Arithmetic {
    Add,
    Subtract,
    Multiply,
    SignedDivide,
    UnsignedDivide,
    SignedFloorDivide,
    SignedRemainder,
    UnsignedRemainder,
    BitAnd,
    BitOr,
    BitXor,
    ShiftLeft,
    SignedShiftRight,
    UnsignedShiftRight
};
struct Arithmetic64 {
    FrameSlot target;
    Arithmetic operation;
    Operand left, right;
};
enum class Comparison {
    Equal,
    NotEqual,
    SignedLess,
    SignedLessEqual,
    SignedGreater,
    SignedGreaterEqual,
    UnsignedLess,
    UnsignedLessEqual,
    UnsignedGreater,
    UnsignedGreaterEqual,
    TextEqual,
    TextNotEqual
};
struct Compare64 {
    FrameSlot target;
    Comparison comparison;
    Operand left, right;
};
struct CodeLabel {
    std::string name;
};
struct Jump {
    CodeLabel target;
};
struct JumpIfNonzero {
    Operand condition;
    CodeLabel target;
};
struct Call {
    CodeLabel target;
};
struct Enter {
    std::uint32_t bytes;
};
struct Return {};
struct GetRV64 {
    FrameSlot target;
};
struct Push64 {
    Operand value;
};
struct Drop {
    std::uint32_t bytes;
};
struct SetRV64 {
    Operand value;
};
struct Move64 {
    FrameSlot target;
    Operand value;
};
struct Negate64 {
    FrameSlot target;
    Operand value;
};
struct BitNot64 {
    FrameSlot target;
    Operand value;
};
enum class InputFormat { Signed, Unsigned, Byte, Boolean, Character, Text };
struct ReadLine {};
struct ParseInput {
    FrameSlot target;
    InputFormat format;
};
enum class OutputFormat { Byte, Signed, Unsigned, Boolean, Character, Text };
struct Output {
    OutputFormat format;
    Operand value;
};
struct Halt {};
using Instruction =
    std::variant<Initialize, SetFP, Arithmetic64, Compare64, Jump,
                 JumpIfNonzero, Call, Enter, Return, GetRV64, Push64, Drop,
                 SetRV64, Move64, Negate64, BitNot64, ReadLine, ParseInput,
                 Output, Halt>;

struct CodeFragment {
    std::string name;
    std::vector<Instruction> instructions;
};
using ConstantValue = std::variant<std::uint64_t, std::string>;
struct ConstantData {
    std::string name;
    ConstantValue value;  // A VM word or UTF-8 text with a slice descriptor.
};
struct ReservedData {
    std::string name;
    std::uint32_t bytes;
};
struct ProgramImage {
    std::vector<CodeFragment> code;
    std::vector<ConstantData> constants;
    std::vector<ReservedData> data;
};

std::uint32_t instructionSize(const Instruction& instruction);
void writeAssembly(const ProgramImage& image, std::ostream& output);

}  // namespace fetor::vm
