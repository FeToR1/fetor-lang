#include <algorithm>
#include <iomanip>
#include <limits>
#include <ostream>
#include <sstream>

#include "fetor/vm_layout.h"
#include "source_debugger.h"

namespace fetor::inspect {
namespace {
constexpr std::uint32_t arrayFieldSize = sizeof(std::uint32_t);
constexpr std::uint32_t arrayHeaderSize = 2 * arrayFieldSize;
constexpr auto maxArrayCells = vm::bankSize / vm::wordSize;
constexpr std::size_t arrayPrintBudget = 8 * 1024;
constexpr std::size_t maxArrayNesting = 64;
constexpr std::uint32_t stringDataBankFlag = 0x80000000u;

std::string quoteText(const std::string& text, char quote = '"') {
    std::ostringstream output;
    output << quote;
    for (const unsigned char byte : text) {
        if (byte == static_cast<unsigned char>(quote) || byte == '\\')
            output << '\\' << char(byte);
        else if (byte == '\n')
            output << "\\n";
        else if (byte == '\r')
            output << "\\r";
        else if (byte == '\t')
            output << "\\t";
        else if (!byte)
            output << "\\0";
        else if (byte < 32 || byte == 127)
            output << "\\x" << std::hex << std::setw(2) << std::setfill('0')
                   << unsigned(byte) << std::dec;
        else
            output << char(byte);
    }
    output << quote;
    return output.str();
}
std::string character(std::uint64_t value) {
    if (value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff))
        return "<invalid char>";
    std::string result;
    if (value < 0x80)
        result += char(value);
    else if (value < 0x800) {
        result += char(0xc0 | (value >> 6));
        result += char(0x80 | (value & 63));
    } else if (value < 0x10000) {
        result += char(0xe0 | (value >> 12));
        result += char(0x80 | ((value >> 6) & 63));
        result += char(0x80 | (value & 63));
    } else {
        result += char(0xf0 | (value >> 18));
        result += char(0x80 | ((value >> 12) & 63));
        result += char(0x80 | ((value >> 6) & 63));
        result += char(0x80 | (value & 63));
    }
    return quoteText(result, '\'');
}
}  // namespace

std::string FrameInspector::value(const DebugType& type, std::uint64_t word,
                                  std::size_t& budget) {
    if (!type.ranks.empty()) {
        if (!word) return "null";
        if (word > std::numeric_limits<std::uint32_t>::max())
            throw CommandError("Invalid array reference");
        if (type.ranks.size() > maxArrayNesting) return "<array nesting limit>";
        if (!budget) return "...";
        const auto reference = static_cast<std::uint32_t>(word);
        const auto header = memory_.memory("Data", reference, arrayHeaderSize);
        const auto rank = static_cast<std::uint32_t>(
            MachineView::bigEndian(header, 0, arrayFieldSize));
        const auto total = static_cast<std::uint32_t>(
            MachineView::bigEndian(header, arrayFieldSize, arrayFieldSize));
        if (!rank || rank != type.ranks.back() || rank > vm::maxArrayRank ||
            total > maxArrayCells)
            throw CommandError("Invalid array shape");
        const auto dimensionsSize = rank * arrayFieldSize;
        const auto dimensions =
            memory_.memory("Data", reference + arrayHeaderSize, dimensionsSize);
        std::vector<std::uint32_t> shape;
        for (std::uint32_t i = 0; i < rank; ++i)
            shape.push_back(static_cast<std::uint32_t>(MachineView::bigEndian(
                dimensions, i * arrayFieldSize, arrayFieldSize)));
        std::uint64_t product = 0;
        if (std::find(shape.begin(), shape.end(), 0) == shape.end()) {
            product = 1;
            for (const auto size : shape) {
                if (size > maxArrayCells / product)
                    throw CommandError("Invalid array size");
                product *= size;
            }
        }
        if (product != total)
            throw CommandError("Array dimensions do not match its size");
        const auto cells =
            memory_.memory("Data", reference + arrayHeaderSize + dimensionsSize,
                           total * vm::wordSize);
        auto elementType = type;
        elementType.ranks.pop_back();
        std::vector<std::uint32_t> indices(rank, 0);
        std::size_t depth = 0, cell = 0;
        std::string result = "[";
        bool active = true;
        while (active) {
            if (indices[depth] == shape[depth]) {
                result += ']';
                if (!depth) {
                    active = false;
                    continue;
                }
                --depth;
                ++indices[depth];
                continue;
            }
            if (indices[depth]) result += ", ";
            if (!budget) {
                result += "...";
                indices[depth] = shape[depth];
                continue;
            }
            --budget;
            if (depth + 1 < rank) {
                ++depth;
                indices[depth] = 0;
                result += '[';
            } else {
                const auto element = MachineView::bigEndian(
                    cells, cell++ * vm::wordSize, vm::wordSize);
                result += value(elementType, element, budget);
                ++indices[depth];
            }
        }
        return result;
    }
    if (type.base == "bool") return word ? "true" : "false";
    if (type.base == "byte") return std::to_string(word & 0xff);
    if (type.base == "uint") return std::to_string(word & 0xffffffff);
    if (type.base == "ulong") return std::to_string(word);
    if (type.base == "int") {
        const auto low = word & 0xffffffff;
        return std::to_string(low & 0x80000000
                                  ? static_cast<std::int64_t>(low) -
                                        (std::int64_t{1} << 32)
                                  : static_cast<std::int64_t>(low));
    }
    if (type.base == "long")
        return word >> 63
                   ? std::to_string(-1 - static_cast<std::int64_t>(~word))
                   : std::to_string(word);
    if (type.base == "char") return character(word);
    if (type.base == "string") {
        const auto reference = static_cast<std::uint32_t>(word >> 32);
        const auto size = static_cast<std::uint32_t>(word);
        const auto bytes = memory_.memory(
            reference & stringDataBankFlag ? "Data" : "Constants",
            reference & ~stringDataBankFlag, size);
        return quoteText({bytes.begin(), bytes.end()});
    }
    return object(word, budget);
}

std::string FrameInspector::object(std::uint64_t word, std::size_t& budget) {
    if (!word) return "null";
    if (!budget) return "...";
    if (word > vm::bankSize - vm::objectHeaderSize)
        throw CommandError("Invalid object reference");
    const auto reference = static_cast<std::uint32_t>(word);
    const auto header = memory_.memory("Data", reference, vm::objectHeaderSize);
    const auto table = static_cast<std::uint32_t>(
        MachineView::bigEndian(header, 0, vm::addressSize));
    const auto* type = debug_.classAt(table);
    if (!type) throw CommandError("Unknown object method table");
    const auto& object = *type;
    if (object.fields.size() !=
        MachineView::bigEndian(header, vm::addressSize, vm::addressSize))
        throw CommandError("Object field count does not match its type");
    if (!activeObjects_.insert(reference).second) return "<cycle>";
    std::string result = object.type.name() + " {";
    const auto fields = memory_.memory(
        "Data", reference + vm::objectHeaderSize,
        static_cast<std::uint32_t>(object.fields.size() * vm::wordSize));
    for (std::size_t i = 0; i < object.fields.size(); ++i) {
        if (i) result += ", ";
        if (!budget) {
            result += "...";
            break;
        }
        --budget;
        const auto& field = object.fields[i];
        const auto stored =
            MachineView::bigEndian(fields, i * vm::wordSize, vm::wordSize);
        result += field.name + " = " + value(field.type, stored, budget);
    }
    activeObjects_.erase(reference);
    return result + "}";
}

Frame FrameInspector::current() {
    const auto registers = memory_.registers();
    if (!registers.count("PC") || !registers.count("FP"))
        throw CommandError("VM did not report PC and FP");
    Frame result;
    result.pc = static_cast<std::uint32_t>(registers.at("PC"));
    result.fp = static_cast<std::uint32_t>(registers.at("FP"));
    result.function = debug_.functionAt(result.pc);
    result.instruction = debug_.instructionAt(result.pc);
    return result;
}

std::optional<FrameInspector::FrameLink> FrameInspector::readFrameLink(
    const Frame& frame) {
    if (frame.fp < vm::frameHeaderSize) return std::nullopt;
    const auto header = memory_.memory(
        "Data", frame.fp - vm::frameHeaderSize, vm::frameHeaderSize);
    return FrameLink{
        static_cast<std::uint32_t>(
            MachineView::bigEndian(header, 0, vm::addressSize)),
        static_cast<std::uint32_t>(MachineView::bigEndian(
            header, vm::frameReturnAddressOffset, vm::addressSize))};
}

std::optional<std::uint32_t> FrameInspector::returnAddress(const Frame& frame) {
    if (const auto link = readFrameLink(frame)) return link->returnAddress;
    return std::nullopt;
}

std::vector<Frame> FrameInspector::frames() {
    std::vector<Frame> result;
    auto frame = current();
    while (frame.function) {
        result.push_back(frame);
        const auto link = readFrameLink(frame);
        if (!link) throw CommandError("Invalid frame chain");
        if (!link->previous) break;
        if (link->previous >= frame.fp)
            throw CommandError("Invalid caller frame");
        const auto pc = link->returnAddress;
        frame = {debug_.functionAt(pc), debug_.instructionAt(pc), pc,
                 link->previous};
    }
    return result;
}

std::vector<Binding> FrameInspector::visible(const Frame& frame) const {
    std::vector<Binding> result;
    if (!frame.function) return result;
    const auto* visibleIds =
        frame.instruction && frame.instruction->expression
            ? &frame.function->expressions.at(*frame.instruction->expression)
                   .visible
            : nullptr;
    const auto add = [&](const auto& variables, bool argument) {
        for (const auto& variable : variables)
            if (visibleIds ? std::find(visibleIds->begin(), visibleIds->end(),
                                       variable.id) != visibleIds->end()
                           : argument)
                result.push_back({&variable, argument});
    };
    add(frame.function->parameters, true);
    add(frame.function->locals, false);
    return result;
}

std::string FrameInspector::read(const Frame& frame, Binding binding) {
    activeObjects_.clear();
    const auto& variable = *binding.variable;
    if (!binding.argument &&
        (!frame.instruction ||
         std::find(frame.instruction->initialized.begin(),
                   frame.instruction->initialized.end(),
                   variable.id) == frame.instruction->initialized.end()))
        return "<may be uninitialized>";
    const auto address = static_cast<std::int64_t>(frame.fp) + variable.slot;
    if (address < 0 || address > vm::bankSize - vm::wordSize)
        return "<invalid frame slot>";
    try {
        const auto bytes = memory_.memory(
            "Data", static_cast<std::uint32_t>(address), vm::wordSize);
        std::size_t budget = arrayPrintBudget;
        return value(variable.type,
                     MachineView::bigEndian(bytes, 0, vm::wordSize), budget);
    } catch (const CommandError& error) {
        return std::string("<unavailable: ") + error.what() + ">";
    }
}

void SourceDebugger::variables(std::ostream& output, bool parameters,
                               const std::string& name) {
    const auto frame = frames_.current();
    if (!frame.function) throw CommandError("No current source function");
    auto bindings =
        parameters ? std::vector<Binding>{} : frames_.visible(frame);
    if (parameters)
        for (const auto& parameter : frame.function->parameters)
            bindings.push_back({&parameter, true});
    bool shown = false;
    for (const auto binding : bindings) {
        const auto& variable = *binding.variable;
        if (name.empty() ? !parameters && binding.argument
                         : variable.name != name)
            continue;
        shown = true;
        output << variable.name;
        if (name.empty()) output << ": " << variable.type.name();
        output << " = " << frames_.read(frame, binding) << '\n';
    }
    if (!shown) {
        if (!name.empty())
            throw CommandError("Variable is not visible: " + name);
        output << (parameters ? "No parameters.\n" : "No visible locals.\n");
    }
}
}  // namespace fetor::inspect
