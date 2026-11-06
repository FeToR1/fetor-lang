#include "debug.h"

#include <iomanip>
#include <limits>
#include <optional>
#include <ostream>
#include <stdexcept>
#include <unordered_map>
#include <vector>

#include "fetor/ir.h"

namespace fetor::vm::detail {
namespace {
constexpr std::uint32_t formatVersion = 1;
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
        }
    }

   private:
    std::ostream& output_;
};

std::vector<std::optional<std::size_t>> owners(const Program& program) {
    std::unordered_map<std::string, std::size_t> labels;
    for (std::size_t i = 0; i < program.code.size(); ++i)
        if (!labels.emplace(program.code[i].name, i).second)
            throw std::invalid_argument(
                "Duplicate code label in debug information");
    const auto position = [&](const CodeLabel& label) {
        const auto found = labels.find(label.name);
        if (found == labels.end())
            throw std::invalid_argument("Missing debug code label: " +
                                        label.name);
        return found->second;
    };
    std::vector<std::optional<std::size_t>> result(program.code.size());
    for (std::size_t i = 0; i < program.debug.functions.size(); ++i) {
        const auto& function = program.debug.functions[i];
        const auto first = position(function.entry),
                   end = position(function.end);
        if (first >= end)
            throw std::invalid_argument(
                "Invalid function range in debug information");
        for (const auto& expression : function.expressions) {
            const auto entry = position(expression.entry);
            if (entry < first || entry >= end)
                throw std::invalid_argument(
                    "Expression entry is outside its function");
        }
        for (auto fragment = first; fragment < end; ++fragment) {
            if (result[fragment])
                throw std::invalid_argument(
                    "Overlapping debug function ranges");
            result[fragment] = i;
        }
    }
    return result;
}
}  // namespace

void writeDebugSection(const Program& program, std::ostream& output) {
    if (program.debug.functions.empty()) return;
    const auto functions = owners(program);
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
    for (std::size_t fragment = 0; fragment < program.code.size(); ++fragment)
        for (const auto& instruction : program.code[fragment].instructions) {
            const auto owner = functions[fragment];
            if (instruction.expression &&
                (!owner ||
                 *instruction.expression >=
                     program.debug.functions[*owner].expressions.size()))
                throw std::invalid_argument(
                    "Invalid instruction expression ID");
            writer.label({instructionLabel(index)});
            writer.label({instructionLabel(++index)});
            writer.word(owner ? *owner : absent);
            writer.word(instruction.expression ? *instruction.expression
                                               : absent);
            writer.origin(instruction.origin);
        }
}
}  // namespace fetor::vm::detail
