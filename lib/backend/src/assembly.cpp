#include <iomanip>
#include <ostream>
#include <sstream>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

#include "debug.h"
#include "fetor/ir.h"
#include "fetor/utils/overloaded.h"
#include "target.h"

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
    void operand(const IndirectSlot& slot) const {
        // A pointer occupies the low 32 bits of a big-endian VM word.
        output << '[';
        operand(FrameSlot{slot.address.offset +
                          static_cast<std::int32_t>(wordSize - addressSize)});
        output << ']';
    }
    template <typename... T>
    void operand(const std::variant<T...>& value) const {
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
    template <typename Target>
    void copy(const char* mnemonic, const Target& target,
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
    void operator()(const ConvertInteger& instruction) const {
        const char* name = nullptr;
        switch (instruction.format) {
            case IntegerFormat::Byte:
                name = "castu8";
                break;
            case IntegerFormat::Signed32:
                name = "casti32";
                break;
            case IntegerFormat::Unsigned32:
                name = "castu32";
                break;
        }
        copy(name, instruction.target, instruction.value);
    }
    void operator()(const CheckShift32& instruction) const {
        output << "checkshift32 ";
        operand(instruction.count);
    }
    void operator()(const AllocateArray& instruction) const {
        output << "allocarray ";
        operand(instruction.target);
        output << ", " << instruction.rank;
    }
    void operator()(const ArrayAddress& instruction) const {
        copy("arrayaddr", instruction.target, instruction.array);
        output << ", " << instruction.rank;
    }
    void operator()(const AllocateObject& instruction) const {
        output << "allocobj ";
        operand(instruction.target);
        output << ", " << instruction.fields << ", " << instruction.table;
    }
    void operator()(const FieldAddress& instruction) const {
        copy("fieldaddr", instruction.target, instruction.object);
        output << ", " << instruction.slot;
    }
    void operator()(const VirtualCall& instruction) const {
        output << "vcall ";
        operand(instruction.object);
        output << ", " << instruction.slot;
    }
    void operator()(const Halt&) const { output << "hlt"; }
};

void validateAssembly(const Program& program) {
    std::unordered_set<std::string> symbols;
    const auto declare = [&](const std::string& name) {
        if (name.empty() || !symbols.insert(name).second)
            throw std::logic_error("Duplicate or empty IR label: " + name);
    };
    std::unordered_map<std::string, std::size_t> codeLabels;
    for (std::size_t i = 0; i < program.code.size(); ++i) {
        const auto& fragment = program.code[i];
        declare(fragment.name);
        codeLabels.emplace(fragment.name, i);
    }
    for (const auto& constant : program.constants) {
        declare(constant.name);
        if (std::holds_alternative<std::string>(constant.value))
            declare(backend::stringDataLabel(constant.name));
    }
    for (const auto& table : program.methodTables) declare(table.label);
    for (const auto& data : program.data) declare(data.name);

    std::vector<const FunctionDebugInfo*> owners(program.code.size());
    std::size_t firstFree = 0;
    for (const auto& function : program.debug.functions) {
        const auto entry = codeLabels.find(function.entry.name);
        if (entry == codeLabels.end() || entry->second < firstFree ||
            function.lastFragment < entry->second ||
            function.lastFragment >= program.code.size())
            throw std::logic_error("Invalid range in IR function metadata");
        firstFree = function.lastFragment + 1;
        for (auto i = entry->second; i < firstFree; ++i) owners[i] = &function;
        for (const auto& expression : function.expressions) {
            const auto group = codeLabels.find(expression.entry.name);
            if (group == codeLabels.end() || group->second < entry->second ||
                group->second >= firstFree)
                throw std::logic_error("IR expression outside its function");
        }
    }

    for (std::size_t i = 0; i < program.code.size(); ++i) {
        for (const auto& instruction : program.code[i].instructions) {
            const auto checkJump = [&](const CodeLabel& target) {
                if (!codeLabels.count(target.name))
                    throw std::logic_error("Unknown IR jump label: " +
                                           target.name);
            };
            if (const auto* jump = std::get_if<Jump>(&instruction.data))
                checkJump(jump->target);
            if (const auto* jump =
                    std::get_if<JumpIfNonzero>(&instruction.data))
                checkJump(jump->target);
            if (instruction.expression &&
                (!owners[i] ||
                 static_cast<std::size_t>(*instruction.expression) >=
                     owners[i]->expressions.size()))
                throw std::logic_error("Unknown IR expression ID");
        }
    }
}

}  // namespace

void writeAssembly(const Program& program, std::ostream& destination) {
    validateAssembly(program);
    std::ostringstream output;
    output << "[section name=program, bank=Code, start=0]\n";
    for (const auto& fragment : program.code) {
        output << fragment.name << ":\n";
        for (const auto& instruction : fragment.instructions) {
            output << "    ";
            std::visit(AssemblyWriter{output}, instruction.data);
            output << '\n';
        }
    }
    if (!program.constants.empty() || !program.methodTables.empty()) {
        output << "\n[section name=literals, bank=Constants, start=0]\n";
        for (const auto& constant : program.constants)
            std::visit(Overloaded{
                           [&](std::uint64_t word) {
                               output << constant.name << ": dq 0x" << std::hex
                                      << word << std::dec << '\n';
                           },
                           [&](const std::string& bytes) {
                               const auto data =
                                   backend::stringDataLabel(constant.name);
                               output << constant.name << ": dd "
                                      << data << ", " << bytes.size() << '\n';
                               output << data << ":\n";
                               for (const unsigned char byte : bytes)
                                   output << "    db 0x" << std::hex
                                          << static_cast<unsigned>(byte)
                                          << std::dec << '\n';
                           },
                       },
                       constant.value);
        for (const auto& table : program.methodTables) {
            output << table.label << ": dd " << table.methods.size() << '\n';
            for (const auto& method : table.methods)
                output << "    dd " << method.name << '\n';
        }
    }
    if (!program.data.empty()) {
        output << "\n[section name=variables, bank=Data, start=0]\n";
        for (const auto& data : program.data)
            output << data.name << ": resb " << data.bytes << '\n';
    }
    detail::writeDebugSection(program, output);
    destination << output.str();
}

}  // namespace fetor::vm
