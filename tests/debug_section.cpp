#include <cstdint>
#include <iostream>
#include <limits>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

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
                const auto label = result.labels.find(value);
                const auto number = label != result.labels.end()
                                        ? label->second
                                        : std::stoull(value, nullptr, 0);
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
    Reader reader(payload.bytes);
    require(reader.bytes(8) == "FETORDBG" && reader.word() == 1 &&
                reader.word() == program.debug.functions.size(),
            "Debug section must identify its format and function count");
    const auto instructionCount = reader.word();
    for (const auto& function : program.debug.functions) {
        require(reader.text() == function.name,
                "Missing serialized function name");
        reader.type(function.returnType);
        reader.origin(function.origin);
        require(reader.word() == payload.labels.at(function.entry.name) &&
                    reader.word() == payload.labels.at(function.end.name) &&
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
        }
    }
    constexpr auto absent = std::numeric_limits<std::uint32_t>::max();
    std::uint32_t pc = 0, count = 0;
    for (const auto& fragment : program.code)
        for (const auto& instruction : fragment.instructions) {
            std::uint32_t owner = absent;
            for (std::size_t i = 0; i < program.debug.functions.size(); ++i) {
                const auto& function = program.debug.functions[i];
                if (payload.labels.at(function.entry.name) <= pc &&
                    pc < payload.labels.at(function.end.name))
                    owner = static_cast<std::uint32_t>(i);
            }
            const auto begin = pc;
            pc += instructionSize(instruction);
            require(reader.word() == begin && reader.word() == pc &&
                        reader.word() == owner &&
                        reader.word() == (instruction.expression
                                              ? *instruction.expression
                                              : absent),
                    "Instruction records must retain exact PC ranges, owners "
                    "and groups");
            reader.origin(instruction.origin);
            ++count;
        }
    require(instructionCount == count && reader.finished(),
            "Debug payload must contain exactly its declared records");
    std::ostringstream formatted;
    formatted << std::hex << std::showbase << std::showpos;
    const auto flags = formatted.flags();
    writeAssembly(program, formatted);
    require(
        formatted.str() == output.str() && formatted.flags() == flags,
        "Debug serialization must not depend on destination stream formatting");
}

void checkInvalidMetadata() {
    auto program = compile(true);
    program.code.front().instructions.front().expression = 0;
    std::ostringstream output;
    output << "unchanged";
    bool rejected = false;
    try {
        writeAssembly(program, output);
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    require(rejected && output.str() == "unchanged",
            "Invalid metadata must not produce a partial listing");
    program = compile(true);
    program.debug.functions[0].origin.location.line = std::uint64_t{1} << 32;
    rejected = false;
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
        checkInvalidMetadata();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
