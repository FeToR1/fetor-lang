#include "debug.h"

#include <iomanip>
#include <limits>
#include <ostream>
#include <stdexcept>

#include "fetor/ir.h"

namespace fetor::vm::detail {
namespace {
constexpr std::uint32_t formatVersion = 3;
constexpr auto absent = std::numeric_limits<std::uint32_t>::max();

class Writer {
   public:
    explicit Writer(std::ostream& output) : output_(output) {}

    void word(std::uint64_t value) {
        if (value > std::numeric_limits<std::uint32_t>::max())
            throw std::overflow_error("Debug value exceeds a 32-bit field");
        output_ << "    dd " << value << '\n';
    }
    void label(const CodeLabel& value) {
        output_ << "    dd " << value.name << '\n';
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
        auto scalar = value;
        scalar.arrayRanks.clear();
        text(scalar.toString());
        word(value.arrayRanks.size());
        for (const auto rank : value.arrayRanks) word(rank);
    }
    void variable(const VariableDebugInfo& value) {
        word(value.id);
        text(value.name);
        type(value.type);
        word(static_cast<std::uint32_t>(value.slot.offset));
        origin(value.origin);
    }
    void ids(const std::vector<std::size_t>& values) {
        word(values.size());
        for (const auto value : values) word(value);
    }
    void function(const FunctionDebugInfo& value) {
        text(value.name);
        type(value.returnType);
        origin(value.origin);
        label(value.entry);
        label(value.end);
        word(value.frameBytes);
        word(value.parameters.size());
        word(value.locals.size());
        word(value.expressions.size());
        for (const auto& parameter : value.parameters) variable(parameter);
        for (const auto& local : value.locals) variable(local);
        for (const auto& expression : value.expressions) {
            origin(expression.origin);
            label(expression.entry);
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
    writer.bytes("FETORDBG");
    writer.word(formatVersion);
    writer.word(program.debug.functions.size());
    writer.word(count);
    for (const auto& function : program.debug.functions)
        writer.function(function);
    std::size_t index = 0;
    for (const auto& fragment : program.code)
        for (const auto& instruction : fragment.instructions) {
            writer.label({instructionLabel(index)});
            writer.label({instructionLabel(index + 1)});
            writer.word(instruction.expression ? *instruction.expression
                                               : absent);
            writer.origin(instruction.origin);
            writer.ids(instruction.initialized);
            ++index;
        }
}
}  // namespace fetor::vm::detail
