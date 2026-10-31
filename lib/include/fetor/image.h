#pragma once

#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <string>
#include <variant>
#include <vector>

namespace fetor::vm {

inline constexpr std::uint32_t bankSize = 0x10000;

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
struct Add64 {
    FrameSlot target;
    Operand left, right;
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
enum class OutputFormat { Byte, Signed, Unsigned, Boolean, Character, Text };
struct Output {
    OutputFormat format;
    Operand value;
};
struct Halt {};
using Instruction =
    std::variant<SetFP, Add64, SetRV64, Move64, Negate64, Output, Halt>;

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
