#pragma once

#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "fetor/location.h"
#include "fetor/type.h"
#include "fetor/vm_layout.h"

namespace fetor::vm {

// The server cannot decode an instruction in the bank's very last byte.
inline constexpr std::uint32_t codeCapacity = bankSize - 1;

struct FrameSlot {
    std::int32_t offset;
};
struct ConstantRef {
    std::string name;
};
struct IndirectSlot {
    FrameSlot address;
};
using Destination = std::variant<FrameSlot, IndirectSlot>;
using Operand = std::variant<FrameSlot, IndirectSlot, ConstantRef>;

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
    Destination target;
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
enum class IntegerFormat { Byte, Signed32, Unsigned32 };
struct ConvertInteger {
    FrameSlot target;
    IntegerFormat format;
    Operand value;
};
struct CheckShift32 {
    Operand count;
};
enum class InputFormat {
    Signed,
    Unsigned,
    Signed32,
    Unsigned32,
    Byte,
    Boolean,
    Character,
    Text
};
struct ParseInput {
    FrameSlot target;
    InputFormat format;
};
struct AllocateArray {
    FrameSlot target;
    std::uint32_t rank;
};
struct ArrayAddress {
    FrameSlot target;
    Operand array;
    std::uint32_t rank;
};
struct AllocateObject {
    FrameSlot target;
    std::uint32_t fields;
    std::string table;
};
struct FieldAddress {
    FrameSlot target, object;
    std::uint32_t slot;
};
struct VirtualCall {
    FrameSlot object;
    std::uint32_t slot;
};
struct Halt {};
using InstructionData =
    std::variant<Initialize, SetFP, Arithmetic64, Compare64, Jump,
                 JumpIfNonzero, Call, Enter, Return, GetRV64, Push64, Drop,
                 SetRV64, Move64, Negate64, BitNot64, ConvertInteger,
                 CheckShift32, ParseInput, AllocateArray, ArrayAddress,
                 AllocateObject, FieldAddress, VirtualCall, Halt>;

using ExpressionId =
    std::size_t;  // Index in the containing function's expressions.

// Exact source location and optional source-level step group.
struct Instruction {
    InstructionData data;
    SourceOrigin origin;
    std::optional<ExpressionId> expression;
    std::vector<std::size_t> initialized;  // Definitely initialized LocalIds
                                           // before this instruction.
};

// An ordered, labeled fragment, not necessarily a basic block. Fallthrough
// continues into the next fragment; jumps and calls refer to symbolic labels.
struct CodeFragment {
    std::string name;
    std::vector<Instruction> instructions;
};
using ConstantValue = std::variant<std::uint64_t, std::string>;
struct ConstantData {
    std::string name;
    ConstantValue value;  // A VM word or UTF-8 text with a slice descriptor.
    SourceOrigin origin;
};
struct ReservedData {
    std::string name;
    std::uint32_t bytes;
    SourceOrigin origin;
};
struct VariableDebugInfo {
    std::size_t id;  // Opaque LocalId from analysis, unique within a function.
    std::string name;
    Type type;
    FrameSlot slot;
    SourceOrigin origin;
};
// One source-level step: an expression statement, condition, print or result.
// All instructions it generates share its ID, including short-circuit branches.
struct ExpressionDebugInfo {
    SourceOrigin origin;
    CodeLabel entry;  // Can label an empty fragment if no code survives.
    std::vector<std::size_t>
        visible;  // Nearest lexical bindings, including parameters.
};
struct FunctionDebugInfo {
    std::string name;
    Type returnType;
    CodeLabel entry;
    std::size_t lastFragment;  // Index in Program::code.
    SourceOrigin origin;
    std::uint32_t frameBytes = 0;
    std::vector<VariableDebugInfo> parameters;  // Signature order.
    std::vector<VariableDebugInfo>
        locals;  // Distinct entries for shadowed names.
    std::vector<ExpressionDebugInfo> expressions;
};
struct DebugInfo {
    // Owned descriptions of emitted functions; no references to AST or CFG.
    std::vector<FunctionDebugInfo> functions;
};
// Target-specific IR. Contains no assembly syntax or encoded instruction sizes.
struct AssemblyLibrary {
    std::string path;
    SourceOrigin origin;
};

struct ObjectField {
    std::string name;
    Type type;
};
struct MethodTable {
    std::string label;
    Type type;
    SourceOrigin origin;
    std::vector<ObjectField> fields;
    std::vector<CodeLabel> methods;
};

struct Program {
    std::vector<CodeFragment> code;
    std::vector<ConstantData> constants;
    std::vector<MethodTable> methodTables;
    std::vector<ReservedData> data;
    DebugInfo debug;
    std::vector<AssemblyLibrary> libraries;
};

FrameSlot parameterSlot(std::size_t index, std::size_t count);
std::size_t constantSize(const ConstantValue& value);
std::uint32_t instructionSize(const InstructionData& instruction);
std::uint32_t instructionSize(const Instruction& instruction);

// Removes only final unconditional jumps to the immediately next fragment.
void optimize(Program& program);
// Printing only serializes IR.
void writeAssembly(const Program& program, std::ostream& output);

}  // namespace fetor::vm
