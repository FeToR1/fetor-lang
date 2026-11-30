#include <algorithm>
#include <cstdint>
#include <iostream>
#include <map>

#include "compiler_fixture.h"
#include "debug_info.h"

namespace {
using namespace fetor::vm;
using fetor::inspect::DebugInfo;
using namespace fetor::test;

struct Payload {
    std::map<std::string, std::uint32_t> labels;
    std::vector<unsigned char> bytes;
    std::uint32_t codeEnd = 0;
};

// Resolve the emitted db/dd directives independently of the format writer.
// Code labels use instruction sizes already checked by the compiler test.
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
                    require(label != result.labels.end(),
                            "Unknown offset base");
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

void checkMetadata(bool optimized) {
    const auto analysis = analyzeExamples({"examples/debug/arrays.fed"});
    const auto program = compile(analysis, optimized);
    const auto assembly = listing(program);
    const auto payload = assembleMetadata(program, assembly);
    require(payload.labels.size() == program.code.size(),
            "Debug addresses must reuse program labels");
    const auto info = DebugInfo::decode(payload.bytes);
    require(info.functions.size() == 3 && !info.instructions.empty() &&
                info.instructions.front().begin == 0 &&
                info.instructions.back().end == payload.codeEnd,
            "Debug address ranges must cover the emitted code");

    const auto* work = info.functionAt(payload.labels.at("work_entry"));
    require(work && work->name == "work" && work->parameters.size() == 2 &&
                work->parameters[0].name == "a" &&
                work->parameters[0].slot == -24 &&
                work->parameters[1].slot == -16 &&
                work->source.file == "examples/debug/arrays.fed",
            "The work record must describe the signature and ABI");

    const auto local = [&](const char* name, const char* type) {
        const auto found = std::find_if(
            work->locals.begin(), work->locals.end(),
            [&](const auto& variable) {
                return variable.name == name && variable.type.name() == type;
            });
        require(found != work->locals.end(),
                std::string("Missing local ") + name);
        return found->id;
    };
    local("grid", "int(,)");
    local("nested", "int()()");
    require(local("value", "int") != local("value", "bool"),
            "Shadowed names must retain distinct lexical identities");

    std::uint32_t pc = 0;
    for (const auto& fragment : program.code) {
        for (const auto& instruction : fragment.instructions) {
            const auto* decoded = info.instructionAt(pc);
            const auto end = pc + instructionSize(instruction);
            require(
                decoded && decoded->begin == pc && decoded->end == end &&
                    decoded->expression == instruction.expression &&
                    decoded->source.line == instruction.origin.location.line &&
                    decoded->initialized.size() ==
                        instruction.initialized.size() &&
                    std::equal(decoded->initialized.begin(),
                               decoded->initialized.end(),
                               instruction.initialized.begin()),
                "Instruction record must preserve PC, source and "
                "initialization");
            pc = end;
        }
    }
}

template <typename Read>
void rejects(Read read) {
    try {
        read();
    } catch (const std::runtime_error&) {
        return;
    }
    throw std::runtime_error("Malformed Portable container was accepted");
}

void checkContainer() {
    // Output of Portable Assemble for [section name=abc] db 0x11.
    const std::string hex =
        "08000000502e54502e54422e0000000000000000000000000000000000000000"
        "0200000001000000000000000000000000000000030000000200000001000000"
        "0000000000000000000000000000000000000000020000000100000000000000"
        "0000000001000100000000000100000000000000000000000100000000000000"
        "0000000001000000110000000003000000616263";
    std::vector<unsigned char> binary;
    for (std::size_t i = 0; i < hex.size(); i += 2)
        binary.push_back(static_cast<unsigned char>(
            std::stoul(hex.substr(i, 2), nullptr, 16)));

    using fetor::inspect::readSection;
    const auto section = readSection(binary, "abc");
    require(section && *section == std::vector<unsigned char>{0x11} &&
                !readSection(binary, "fetor_debug"),
            "Portable tables must locate named sections and allow absent debug "
            "info");
    for (std::size_t size = 0; size < binary.size(); ++size)
        rejects([&] {
            readSection({binary.begin(), binary.begin() + size}, "abc");
        });
    const auto sectionCount = 12 + 5 * sizeof(std::uint32_t);
    std::fill_n(binary.begin() + sectionCount, sizeof(std::uint32_t), 0xff);
    rejects([&] { readSection(binary, "abc"); });
}
}  // namespace

int main() {
    try {
        checkMetadata(false);
        checkMetadata(true);
        checkContainer();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
