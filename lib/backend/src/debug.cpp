#include "debug.h"

#include <iomanip>
#include <limits>
#include <ostream>
#include <stdexcept>

#include "fetor/debug_format.h"
#include "fetor/ir.h"

namespace fetor::vm::detail {
namespace {
constexpr auto absent = std::numeric_limits<std::uint32_t>::max();

class Writer {
   public:
    explicit Writer(std::ostream& output) : output_(output) {}

    void word(std::uint64_t value) {
        if (value > std::numeric_limits<std::uint32_t>::max())
            throw std::overflow_error("Debug value exceeds a 32-bit field");
        output_ << "    dd " << value << '\n';
    }
    void address(const std::string& label, std::uint64_t offset = 0) {
        output_ << "    dd " << label;
        if (offset) output_ << " + " << offset;
        output_ << '\n';
    }
    void bytes(const std::string& value) {
        constexpr std::size_t perLine = 16;
        for (std::size_t i = 0; i < value.size(); ++i) {
            output_ << (i % perLine == 0 ? "    db " : ", ");
            output_ << "0x" << std::hex
                    << static_cast<unsigned>(
                           static_cast<unsigned char>(value[i]))
                    << std::dec;
            if (i % perLine == perLine - 1 || i + 1 == value.size())
                output_ << '\n';
        }
    }
    void text(const std::string& value) {
        word(value.size());
        bytes(value);
    }
    void origin(const SourceOrigin& value) {
        text(value.sourceName);
        word(value.location.line);
        word(value.location.column);
    }
    void type(const Type& value) {
        text(value.baseType().toString());
        word(value.arrayRanks().size());
        for (const auto rank : value.arrayRanks()) word(rank);
    }
    void variable(const VariableDebugInfo& value) {
        word(static_cast<std::size_t>(value.id));
        text(value.name);
        type(value.type);
        word(static_cast<std::uint32_t>(value.slot.offset));
        origin(value.origin);
    }
    void ids(const std::vector<LocalId>& values) {
        word(values.size());
        for (const auto value : values) word(static_cast<std::size_t>(value));
    }
    void function(const FunctionDebugInfo& value, const CodeFragment& tail) {
        text(value.name);
        type(value.returnType);
        origin(value.origin);
        address(value.entry.name);
        std::uint64_t tailBytes = 0;
        for (const auto& instruction : tail.instructions)
            tailBytes += instructionSize(instruction);
        address(tail.name, tailBytes);
        word(value.frameBytes);
        word(value.parameters.size());
        word(value.locals.size());
        word(value.expressions.size());
        for (const auto& parameter : value.parameters) variable(parameter);
        for (const auto& local : value.locals) variable(local);
        for (const auto& expression : value.expressions) {
            origin(expression.origin);
            address(expression.entry.name);
            ids(expression.visible);
        }
    }

   private:
    std::ostream& output_;
};

}  // namespace

void writeDebugSection(const Program& program, std::ostream& output) {
    if (program.debug.functions.empty()) return;
    std::size_t count = 0;
    for (const auto& fragment : program.code)
        count += fragment.instructions.size();
    output << "\n[section name=fetor_debug]\n";
    Writer writer(output);
    writer.bytes(debug_format::signature);
    writer.word(program.debug.functions.size());
    writer.word(count);
    for (const auto& function : program.debug.functions)
        writer.function(function, program.code.at(function.lastFragment));
    for (const auto& fragment : program.code) {
        std::uint64_t offset = 0;
        for (const auto& instruction : fragment.instructions) {
            writer.address(fragment.name, offset);
            offset += instructionSize(instruction);
            writer.address(fragment.name, offset);
            writer.word(instruction.expression
                            ? static_cast<std::size_t>(*instruction.expression)
                            : absent);
            writer.origin(instruction.origin);
            writer.ids(instruction.initialized);
        }
    }
    writer.word(program.methodTables.size());
    for (const auto& table : program.methodTables) {
        writer.address(table.label);
        writer.type(table.type);
        writer.word(table.fields.size());
        for (const auto& field : table.fields) {
            writer.text(field.name);
            writer.type(field.type);
        }
    }
}
}  // namespace fetor::vm::detail
