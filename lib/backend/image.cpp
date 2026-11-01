#include "fetor/image.h"

#include <iomanip>
#include <ostream>
#include <sstream>
#include <stdexcept>

#include "fetor/utils/overloaded.h"

namespace fetor::vm {
namespace {

const char* mnemonic(Arithmetic operation) {
    switch (operation) {
        case Arithmetic::Add:
            return "add64";
        case Arithmetic::Subtract:
            return "sub64";
        case Arithmetic::Multiply:
            return "mul64";
        case Arithmetic::SignedDivide:
            return "sdiv64";
        case Arithmetic::UnsignedDivide:
            return "udiv64";
        case Arithmetic::SignedFloorDivide:
            return "fdiv64";
        case Arithmetic::SignedRemainder:
            return "srem64";
        case Arithmetic::UnsignedRemainder:
            return "urem64";
        case Arithmetic::BitAnd:
            return "and64";
        case Arithmetic::BitOr:
            return "or64";
        case Arithmetic::BitXor:
            return "xor64";
        case Arithmetic::ShiftLeft:
            return "shl64";
        case Arithmetic::SignedShiftRight:
            return "sar64";
        case Arithmetic::UnsignedShiftRight:
            return "shr64";
    }
    throw std::logic_error("Unexpected arithmetic operation");
}

const char* mnemonic(InputFormat format) {
    switch (format) {
        case InputFormat::Signed:
            return "parsei64";
        case InputFormat::Unsigned:
            return "parseu64";
        case InputFormat::Byte:
            return "parsebyte";
        case InputFormat::Boolean:
            return "parsebool";
        case InputFormat::Character:
            return "parsechar";
        case InputFormat::Text:
            return "parsetext";
    }
    throw std::logic_error("Unexpected input format");
}

const char* mnemonic(Comparison comparison) {
    switch (comparison) {
        case Comparison::Equal:
            return "eq64";
        case Comparison::NotEqual:
            return "ne64";
        case Comparison::SignedLess:
            return "slt64";
        case Comparison::SignedLessEqual:
            return "sle64";
        case Comparison::SignedGreater:
            return "sgt64";
        case Comparison::SignedGreaterEqual:
            return "sge64";
        case Comparison::UnsignedLess:
            return "ult64";
        case Comparison::UnsignedLessEqual:
            return "ule64";
        case Comparison::UnsignedGreater:
            return "ugt64";
        case Comparison::UnsignedGreaterEqual:
            return "uge64";
        case Comparison::TextEqual:
            return "eqtext";
        case Comparison::TextNotEqual:
            return "netext";
    }
    throw std::logic_error("Unexpected comparison");
}

const char* mnemonic(OutputFormat format) {
    switch (format) {
        case OutputFormat::Byte:
            return "out8";
        case OutputFormat::Signed:
            return "outi64";
        case OutputFormat::Unsigned:
            return "outu64";
        case OutputFormat::Boolean:
            return "outbool";
        case OutputFormat::Character:
            return "outchar";
        case OutputFormat::Text:
            return "outtext";
    }
    throw std::logic_error("Unexpected output format");
}

struct AssemblyWriter {
    std::ostream& output;

    void operand(const FrameSlot& slot) const {
        output << "[FP";
        if (slot.offset >= 0) output << '+';
        output << slot.offset << ']';
    }
    void operand(const ConstantRef& constant) const {
        output << '(' << constant.name << ')';
    }
    void operand(const Operand& value) const {
        std::visit([&](const auto& node) { operand(node); }, value);
    }
    void operator()(const SetFP& instruction) const {
        output << "setfp " << instruction.address;
    }
    void operator()(const Initialize&) const { output << "init"; }
    void binary(const char* mnemonic, const FrameSlot& target,
                const Operand& left, const Operand& right) const {
        output << mnemonic << ' ';
        operand(target);
        output << ", ";
        operand(left);
        output << ", ";
        operand(right);
    }
    void operator()(const Arithmetic64& instruction) const {
        binary(mnemonic(instruction.operation), instruction.target,
               instruction.left, instruction.right);
    }
    void operator()(const Compare64& instruction) const {
        binary(mnemonic(instruction.comparison), instruction.target,
               instruction.left, instruction.right);
    }
    void operator()(const Jump& instruction) const {
        output << "jmp " << instruction.target.name;
    }
    void operator()(const JumpIfNonzero& instruction) const {
        output << "jnz ";
        operand(instruction.condition);
        output << ", " << instruction.target.name;
    }
    void operator()(const Call& instruction) const {
        output << "call " << instruction.target.name;
    }
    void operator()(const Enter& instruction) const {
        output << "enter " << instruction.bytes;
    }
    void operator()(const Return&) const { output << "ret"; }
    void operator()(const GetRV64& instruction) const {
        output << "getrv64 ";
        operand(instruction.target);
    }
    void operator()(const Push64& instruction) const {
        output << "push64 ";
        operand(instruction.value);
    }
    void operator()(const Drop& instruction) const {
        output << "drop " << instruction.bytes;
    }
    void operator()(const SetRV64& instruction) const {
        output << "setrv64 ";
        operand(instruction.value);
    }
    void copy(const char* mnemonic, const FrameSlot& target,
              const Operand& value) const {
        output << mnemonic << ' ';
        operand(target);
        output << ", ";
        operand(value);
    }
    void operator()(const Move64& instruction) const {
        copy("mov64", instruction.target, instruction.value);
    }
    void operator()(const Negate64& instruction) const {
        copy("neg64", instruction.target, instruction.value);
    }
    void operator()(const BitNot64& instruction) const {
        copy("not64", instruction.target, instruction.value);
    }
    void operator()(const ParseInput& instruction) const {
        output << mnemonic(instruction.format) << ' ';
        operand(instruction.target);
    }
    void operator()(const ReadLine&) const { output << "readline"; }
    void operator()(const Output& instruction) const {
        output << mnemonic(instruction.format) << ' ';
        operand(instruction.value);
    }
    void operator()(const Halt&) const { output << "hlt"; }
};

}  // namespace

std::size_t constantSize(const ConstantValue& value) {
    return std::visit(Overloaded{
                          [](std::uint64_t) { return std::size_t{wordSize}; },
                          [](const std::string& text) {
                              return stringDescriptorSize + text.size();
                          },
                      },
                      value);
}

std::uint32_t instructionSize(const Instruction& instruction) {
    return std::visit(Overloaded{
                          [](const SetFP&) { return 5u; },
                          [](const Initialize&) { return 1u; },
                          [](const Arithmetic64&) { return 15u; },
                          [](const Compare64&) { return 15u; },
                          [](const Jump&) { return 5u; },
                          [](const JumpIfNonzero&) { return 10u; },
                          [](const Call&) { return 5u; },
                          [](const Enter&) { return 5u; },
                          [](const Return&) { return 1u; },
                          [](const GetRV64&) { return 6u; },
                          [](const Push64&) { return 6u; },
                          [](const Drop&) { return 5u; },
                          [](const SetRV64&) { return 6u; },
                          [](const Move64&) { return 10u; },
                          [](const Negate64&) { return 10u; },
                          [](const BitNot64&) { return 10u; },
                          [](const ParseInput&) { return 6u; },
                          [](const ReadLine&) { return 1u; },
                          [](const Output&) { return 6u; },
                          [](const Halt&) { return 1u; },
                      },
                      instruction);
}

void writeAssembly(const ProgramImage& image, std::ostream& destination) {
    std::ostringstream output;
    output << "[section name=program, bank=Code, start=0]\n";
    for (const auto& fragment : image.code) {
        output << fragment.name << ":\n";
        for (const auto& instruction : fragment.instructions) {
            output << "    ";
            std::visit(AssemblyWriter{output}, instruction);
            output << '\n';
        }
    }
    if (!image.constants.empty()) {
        output << "\n[section name=literals, bank=Constants, start=0]\n";
        for (const auto& constant : image.constants)
            std::visit(Overloaded{
                           [&](std::uint64_t word) {
                               output << constant.name << ": dq 0x" << std::hex
                                      << word << std::dec << '\n';
                           },
                           [&](const std::string& bytes) {
                               output << constant.name << ": dd "
                                      << constant.name << "_bytes, "
                                      << bytes.size() << '\n';
                               output << constant.name << "_bytes:\n";
                               for (const unsigned char byte : bytes)
                                   output << "    db 0x" << std::hex
                                          << static_cast<unsigned>(byte)
                                          << std::dec << '\n';
                           },
                       },
                       constant.value);
    }
    if (!image.data.empty()) {
        output << "\n[section name=variables, bank=Data, start=0]\n";
        for (const auto& data : image.data)
            output << data.name << ": resb " << data.bytes << '\n';
    }
    destination << output.str();
}

}  // namespace fetor::vm
