#include "fetor/image.h"

#include <iomanip>
#include <ostream>
#include <sstream>

#include "fetor/utils/overloaded.h"

namespace fetor::vm {
namespace {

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
    void operator()(const Add64& instruction) const {
        output << "add64 ";
        operand(instruction.target);
        output << ", ";
        operand(instruction.left);
        output << ", ";
        operand(instruction.right);
    }
    void operator()(const SetRV64& instruction) const {
        output << "setrv64 ";
        operand(instruction.value);
    }
    void operator()(const Halt&) const { output << "hlt"; }
};

}  // namespace

std::uint32_t instructionSize(const Instruction& instruction) {
    return std::visit(Overloaded{
                          [](const SetFP&) { return 5u; },
                          [](const Add64&) { return 15u; },
                          [](const SetRV64&) { return 6u; },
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
            output << constant.name << ": dq 0x" << std::hex << constant.value
                   << std::dec << '\n';
    }
    if (!image.data.empty()) {
        output << "\n[section name=variables, bank=Data, start=0]\n";
        for (const auto& data : image.data)
            output << data.name << ": resb " << data.bytes << '\n';
    }
    destination << output.str();
}

}  // namespace fetor::vm
