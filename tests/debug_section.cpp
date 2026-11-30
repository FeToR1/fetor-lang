#include <cstdint>
#include <iostream>
#include <limits>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "debug_info.h"
#include "fetor/codegen.h"
#include "fetor/parse.h"

namespace {
using namespace fetor::vm;

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

struct Payload {
    std::map<std::string, std::uint32_t> labels;
    std::vector<unsigned char> bytes;
    std::uint32_t codeEnd = 0;
};

// Resolve the emitted db/dd directives independently of the format writer.
// Code labels use instruction sizes already checked by the code generation
// tests.
Payload assembleMetadata(const Program& program, const std::string& listing) {
    std::vector<std::uint32_t> sizes;
    for (const auto& fragment : program.code)
        for (const auto& instruction : fragment.instructions)
            sizes.push_back(instructionSize(instruction));
    Payload result;
    std::istringstream input(listing);
    std::string line;
    std::uint32_t pc = 0;
    std::size_t instruction = 0;
    bool code = false, debug = false;
    while (std::getline(input, line)) {
        if (line.empty()) continue;
        if (line.front() == '[') {
            code = line == "[section name=program, bank=Code, start=0]";
            debug = line == "[section name=fetor_debug]";
            continue;
        }
        if (code) {
            if (line.back() == ':') {
                require(
                    result.labels.emplace(line.substr(0, line.size() - 1), pc)
                        .second,
                    "Debug labels must not collide with code labels");
            } else {
                require(instruction < sizes.size(),
                        "Unexpected code instruction");
                pc += sizes[instruction++];
            }
        } else if (debug) {
            std::istringstream directive(line);
            std::string kind, value;
            directive >> kind;
            require(kind == "db" || kind == "dd", "Unexpected debug directive");
            while (std::getline(directive, value, ',')) {
                const auto first = value.find_first_not_of(' ');
                require(first != std::string::npos, "Empty debug field");
                value.erase(0, first);
                const auto plus = value.find(" + ");
                const auto label = result.labels.find(value.substr(0, plus));
                auto number = label != result.labels.end()
                                  ? label->second
                                  : std::stoull(value, nullptr, 0);
                if (plus != std::string::npos) {
                    require(label != result.labels.end(), "Unknown offset base");
                    number += std::stoull(value.substr(plus + 3));
                }
                if (kind == "db") {
                    require(number <= 255, "Byte field exceeds its width");
                    result.bytes.push_back(static_cast<unsigned char>(number));
                } else {
                    require(number <= 0xffffffff,
                            "Word field exceeds its width");
                    for (const auto shift : {24, 16, 8, 0})
                        result.bytes.push_back(
                            static_cast<unsigned char>(number >> shift));
                }
            }
        }
    }
    require(instruction == sizes.size() && !result.bytes.empty(),
            "Listing must contain all instructions and its debug section");
    result.codeEnd = pc;
    return result;
}

class Reader {
   public:
    explicit Reader(const std::vector<unsigned char>& bytes) : bytes_(bytes) {}
    std::uint32_t word() {
        require(bytes_.size() - position_ >= 4, "Truncated debug word");
        std::uint32_t value = 0;
        for (unsigned i = 0; i < 4; ++i)
            value = (value << 8) | bytes_[position_++];
        return value;
    }
    std::string bytes(std::size_t count) {
        require(count <= bytes_.size() - position_, "Truncated debug string");
        std::string value(bytes_.begin() + position_,
                          bytes_.begin() + position_ + count);
        position_ += count;
        return value;
    }
    std::string text() { return bytes(word()); }
    void origin(const fetor::SourceOrigin& expected) {
        require(text() == expected.sourceName &&
                    word() == expected.location.line &&
                    word() == expected.location.column,
                "Serialized source origin differs from IR");
    }
    void type(const fetor::Type& expected) {
        auto base = expected;
        while (base.isArray()) base = base.elementType();
        require(
            text() == base.toString() && word() == expected.arrayRanks.size(),
            "Serialized type must retain its base and array nesting");
        for (const auto rank : expected.arrayRanks)
            require(word() == rank, "Serialized type lost an array rank");
    }
    void variable(const VariableDebugInfo& expected) {
        require(word() == expected.id && text() == expected.name,
                "Serialized variable identity differs from IR");
        type(expected.type);
        require(word() == static_cast<std::uint32_t>(expected.slot.offset),
                "Frame displacements must preserve negative parameter offsets");
        origin(expected.origin);
    }
    void ids(const std::vector<std::size_t>& expected) {
        require(word() == expected.size(), "Wrong binding count");
        for (const auto id : expected)
            require(word() == id, "Wrong binding ID");
    }
    bool finished() const { return position_ == bytes_.size(); }

   private:
    const std::vector<unsigned char>& bytes_;
    std::size_t position_ = 0;
};

Program compile(bool optimized) {
    auto parsed = fetor::parse(
        "function helper(a as int, b as int) as int "
        "dim value as int value = a + b; "
        "if a > 0 then dim value as bool value = false; print(value); end if "
        "value end function "
        "function main() as int dim items as int(,) dim pending as long()(,) "
        "items = array(2, 3); items(1, 2) = helper(20, 22); items(1, 2) end "
        "function");
    require(parsed.tree && parsed.errors.empty(),
            "Cannot parse section fixture");
    std::vector<fetor::SourceFile> files;
    files.push_back({"dir\\file \xd0\xb0.fed", std::move(parsed.tree)});
    auto result = fetor::generate(fetor::analyze(std::move(files)), optimized);
    require(std::holds_alternative<Program>(result),
            "Cannot generate section fixture");
    return std::get<Program>(std::move(result));
}

void checkSection(bool optimized) {
    const auto program = compile(optimized);
    std::ostringstream output;
    writeAssembly(program, output);
    const auto payload = assembleMetadata(program, output.str());
    require(payload.labels.size() == program.code.size() &&
                output.str().find("__fetor_pc_") == std::string::npos &&
                output.str().find("main_end:") == std::string::npos &&
                output.str().find("helper_end:") == std::string::npos,
            "Debug information must reuse the program's code labels");
    Reader reader(payload.bytes);
    require(reader.bytes(8) == "FETORDBG" && reader.word() == 3 &&
                reader.word() == program.debug.functions.size(),
            "Debug section must identify its format and function count");
    const auto instructionCount = reader.word();
    for (std::size_t i = 0; i < program.debug.functions.size(); ++i) {
        const auto& function = program.debug.functions[i];
        const auto end = i + 1 < program.debug.functions.size()
                             ? payload.labels.at(
                                   program.debug.functions[i + 1].entry.name)
                             : payload.codeEnd;
        require(reader.text() == function.name,
                "Missing serialized function name");
        reader.type(function.returnType);
        reader.origin(function.origin);
        require(reader.word() == payload.labels.at(function.entry.name) &&
                    reader.word() == end &&
                    reader.word() == function.frameBytes &&
                    reader.word() == function.parameters.size() &&
                    reader.word() == function.locals.size() &&
                    reader.word() == function.expressions.size(),
                "Function records must describe resolved code ranges and frame "
                "layout");
        for (const auto& parameter : function.parameters)
            reader.variable(parameter);
        for (const auto& local : function.locals) reader.variable(local);
        for (const auto& expression : function.expressions) {
            reader.origin(expression.origin);
            require(
                reader.word() == payload.labels.at(expression.entry.name),
                "Expression entries must resolve through emitted code labels");
            reader.ids(expression.visible);
        }
    }
    constexpr auto absent = std::numeric_limits<std::uint32_t>::max();
    std::uint32_t pc = 0, count = 0;
    for (const auto& fragment : program.code)
        for (const auto& instruction : fragment.instructions) {
            const auto begin = pc;
            pc += instructionSize(instruction);
            require(
                reader.word() == begin && reader.word() == pc &&
                    reader.word() == (instruction.expression
                                          ? *instruction.expression
                                          : absent),
                "Instruction records must retain exact PC ranges and groups");
            reader.origin(instruction.origin);
            reader.ids(instruction.initialized);
            ++count;
        }
    require(instructionCount == count && reader.finished(),
            "Debug payload must contain exactly its declared records");
    const auto decoded = fetor::inspect::DebugInfo::decode(payload.bytes);
    require(
        decoded.functions.size() == program.debug.functions.size() &&
            decoded.instructions.size() == count &&
            decoded.functions[1].parameters[0].slot == -24 &&
            decoded.functions[0].locals.size() == 2 &&
            decoded.functions[0].source.file ==
                program.debug.functions[0].origin.sourceName &&
            decoded.functionAt(decoded.functions[1].entry)->name == "helper" &&
            decoded.instructionAt(0)->end == 1,
        "The inspector must decode the compiler's metadata independently");
    std::ostringstream formatted;
    formatted << std::hex << std::showbase << std::showpos;
    const auto flags = formatted.flags();
    writeAssembly(program, formatted);
    require(
        formatted.str() == output.str() && formatted.flags() == flags,
        "Debug serialization must not depend on destination stream formatting");
}

void checkFieldLimit() {
    if (sizeof(std::size_t) <= sizeof(std::uint32_t)) return;
    auto program = compile(true);
    program.debug.functions[0].origin.location.line =
        static_cast<std::size_t>(std::uint64_t{1} << 32);
    std::ostringstream output;
    output << "unchanged";
    bool rejected = false;
    try {
        writeAssembly(program, output);
    } catch (const std::overflow_error&) {
        rejected = true;
    }
    require(rejected && output.str() == "unchanged",
            "Debug fields must be checked before narrowing to 32 bits");
}
}  // namespace

int main() {
    try {
        checkSection(false);
        checkSection(true);
        checkFieldLimit();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
