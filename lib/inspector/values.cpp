#include <algorithm>
#include <iomanip>
#include <ostream>
#include <sstream>

#include "source_debugger.h"

namespace fetor::inspect {
namespace {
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

std::string SourceDebugger::value(const DebugType& type, std::uint64_t word,
                                  std::size_t& budget) {
    return value(ValueLocation{type, word, {}}, budget);
}

std::string SourceDebugger::formatValue(const ValueLocation& location) {
    std::size_t budget = 8192;
    return value(location, budget);
}

ArrayView SourceDebugger::arrayView(const ValueLocation& location) {
    if (location.array) return *location.array;
    if (location.type.ranks.empty() || !location.word ||
        location.word > 0xffffffff)
        throw CommandError("Invalid array reference");
    const auto reference = static_cast<std::uint32_t>(location.word);
    const auto header = machine_.memory("Data", reference, 8);
    const auto rank =
        static_cast<std::uint32_t>(Machine::bigEndian(header, 0, 4));
    const auto total =
        static_cast<std::uint32_t>(Machine::bigEndian(header, 4, 4));
    if (!rank || rank != location.type.ranks.back() || rank > 8191 ||
        total > 8192)
        throw CommandError("Invalid array shape");
    const auto dimensions = machine_.memory("Data", reference + 8, rank * 4);
    std::vector<std::uint32_t> shape;
    for (std::uint32_t i = 0; i < rank; ++i)
        shape.push_back(static_cast<std::uint32_t>(
            Machine::bigEndian(dimensions, i * 4, 4)));
    std::uint64_t product = 0;
    if (std::find(shape.begin(), shape.end(), 0) == shape.end()) {
        product = 1;
        for (const auto size : shape) {
            if (size > 8192 / product) throw CommandError("Invalid array size");
            product *= size;
        }
    }
    if (product != total)
        throw CommandError("Array dimensions do not match its size");
    const auto data = reference + 8 + rank * 4;
    if (data > 65536 || total > (65536 - data) / 8)
        throw CommandError("Array is outside the Data bank");
    return {std::move(shape), data, total};
}

std::vector<ValueChild> SourceDebugger::children(const ValueLocation& location,
                                                 std::uint32_t start,
                                                 std::uint32_t count) {
    const auto view = arrayView(location);
    const auto size = view.shape.front();
    if (start >= size) return {};
    count = std::min({count, size - start, 8192u});
    auto type = location.type;
    if (--type.ranks.back() == 0) type.ranks.pop_back();
    std::vector<std::uint32_t> remaining(view.shape.begin() + 1,
                                         view.shape.end());
    const auto stride = view.total / size;
    std::vector<unsigned char> cells;
    if (remaining.empty())
        cells = machine_.memory("Data", view.data + start * 8, count * 8);
    std::vector<ValueChild> result;
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto index = start + i;
        const auto address = view.data + index * stride * 8;
        ValueLocation child{type, location.word, {}};
        if (remaining.empty())
            child.word = Machine::bigEndian(cells, i * 8, 8);
        else
            child.array = ArrayView{remaining, address, stride};
        result.push_back(
            {"[" + std::to_string(index) + "]", std::move(child), address});
    }
    return result;
}

std::string SourceDebugger::value(const ValueLocation& location,
                                  std::size_t& budget) {
    const auto& type = location.type;
    const auto word = location.word;
    if (!type.ranks.empty()) {
        if (!word) return "null";
        if (word > 0xffffffff) throw CommandError("Invalid array reference");
        if (type.ranks.size() > 64) return "<array nesting limit>";
        if (!budget) return "...";
        const auto view = arrayView(location);
        const auto& shape = view.shape;
        const auto rank = shape.size();
        const auto cells = machine_.memory("Data", view.data, view.total * 8);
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
                result +=
                    value(elementType, Machine::bigEndian(cells, cell++ * 8, 8),
                          budget);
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
        const auto bytes =
            machine_.memory(reference & 0x80000000 ? "Data" : "Constants",
                            reference & 0x7fffffff, size);
        return quoteText({bytes.begin(), bytes.end()});
    }
    throw CommandError("Unsupported debug type: " + type.name());
}

std::vector<InspectedVariable> SourceDebugger::inspectVariables(
    const Frame& frame, bool parameters) {
    if (!frame.function) throw CommandError("No current source function");
    if (!parameters && info_.version < 3)
        throw CommandError("Rebuild the binary for variable scope information");
    std::vector<std::uint32_t> visible;
    if (frame.instruction && frame.instruction->expression)
        visible = frame.function->expressions.at(*frame.instruction->expression)
                      .visible;
    else
        for (const auto& parameter : frame.function->parameters)
            visible.push_back(parameter.id);
    const auto contains = [](const auto& ids, auto id) {
        return std::find(ids.begin(), ids.end(), id) != ids.end();
    };
    std::vector<InspectedVariable> result;
    const auto read = [&](const DebugVariable& variable, bool argument) {
        if (!parameters && !contains(visible, variable.id)) return;
        InspectedVariable value{&variable, {}, {}, ""};
        if (!argument &&
            (!frame.instruction ||
             !contains(frame.instruction->initialized, variable.id))) {
            value.error = "<may be uninitialized>";
        } else {
            const auto address =
                static_cast<std::int64_t>(frame.fp) + variable.slot;
            if (address < 0 || address > 65528)
                value.error = "<invalid frame slot>";
            else
                try {
                    value.address = static_cast<std::uint32_t>(address);
                    const auto bytes =
                        machine_.memory("Data", *value.address, 8);
                    value.word = Machine::bigEndian(bytes, 0, 8);
                } catch (const CommandError& error) {
                    value.error =
                        "<unavailable: " + std::string(error.what()) + ">";
                }
        }
        result.push_back(std::move(value));
    };
    if (parameters)
        for (const auto& variable : frame.function->parameters)
            read(variable, true);
    if (!parameters)
        for (const auto& variable : frame.function->locals)
            read(variable, false);
    return result;
}

void SourceDebugger::variables(std::ostream& output, bool parameters,
                               const std::string& name) {
    const auto frame = current();
    auto values = inspectVariables(frame, parameters);
    if (!name.empty()) {
        auto arguments = inspectVariables(frame, true);
        for (const auto& argument : arguments) {
            bool visible = false;
            if (frame.instruction && frame.instruction->expression) {
                const auto& ids = frame.function->expressions
                                      .at(*frame.instruction->expression)
                                      .visible;
                visible = std::find(ids.begin(), ids.end(),
                                    argument.variable->id) != ids.end();
            }
            if (visible) values.push_back(argument);
        }
    }
    bool shown = false;
    for (const auto& item : values) {
        const auto& variable = *item.variable;
        if (!name.empty() && variable.name != name) continue;
        shown = true;
        output << variable.name;
        if (name.empty()) output << ": " << variable.type.name();
        output << " = ";
        if (!item.word)
            output << item.error;
        else
            try {
                output << formatValue({variable.type, *item.word, {}});
            } catch (const CommandError& error) {
                output << "<unavailable: " << error.what() << ">";
            }
        output << '\n';
    }
    if (!shown) {
        if (!name.empty())
            throw CommandError("Variable is not visible: " + name);
        output << (parameters ? "No parameters.\n" : "No visible locals.\n");
    }
}
}  // namespace fetor::inspect
