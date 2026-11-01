#include "fetor/codegen.h"

#include <algorithm>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <limits>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>

#include "fetor/parse.h"

namespace {

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

fetor::AnalysisResult analyze(const std::string& source) {
    auto parsed = fetor::parse(source);
    require(parsed.tree && parsed.errors.empty(), "Cannot parse test input");
    std::vector<fetor::SourceFile> files;
    files.push_back({"codegen.fed", std::move(parsed.tree)});
    return fetor::analyze(std::move(files));
}

fetor::GenerationResult compile(const std::string& source) {
    return fetor::generate(analyze(source));
}

std::vector<fetor::vm::Instruction> instructions(
    const fetor::vm::ProgramImage& image) {
    std::vector<fetor::vm::Instruction> result;
    for (const auto& fragment : image.code)
        result.insert(result.end(), fragment.instructions.begin(),
                      fragment.instructions.end());
    return result;
}

fetor::vm::ProgramImage expression(const std::string& expression) {
    auto result =
        compile("function main() as int " + expression + " end function");
    require(std::holds_alternative<fetor::vm::ProgramImage>(result),
            "Rejected supported expression: " + expression.substr(0, 80));
    return std::get<fetor::vm::ProgramImage>(std::move(result));
}

void rejects(const std::string& source, const std::string& message) {
    auto result = compile(source);
    const auto* errors =
        std::get_if<std::vector<fetor::AnalysisError>>(&result);
    require(errors && !errors->empty() &&
                errors->front().message.find(message) != std::string::npos,
            "Expected generation failure: " + message);
}

void checkListing() {
    const auto image = expression("20 + 22");
    std::ostringstream output;
    fetor::vm::writeAssembly(image, output);
    require(output.str() ==
                "[section name=program, bank=Code, start=0]\n"
                "main_entry:\n"
                "    setfp 0\n"
                "main_b0:\n"
                "    add64 [FP+0], (const_0), (const_1)\n"
                "    setrv64 [FP+0]\n"
                "    hlt\n"
                "\n[section name=literals, bank=Constants, start=0]\n"
                "const_0: dq 0x14\n"
                "const_1: dq 0x16\n"
                "\n[section name=variables, bank=Data, start=0]\n"
                "frame: resb 8\n",
            "Unexpected assembly for 20 + 22");
    std::uint32_t size = 0;
    for (const auto& instruction : instructions(image))
        size += fetor::vm::instructionSize(instruction);
    require(size == 27 && image.data.at(0).bytes == 8,
            "Instruction sizes and temporary storage must match the VM");
    std::ostringstream formatted;
    formatted << std::hex << std::showbase << std::showpos;
    const auto flags = formatted.flags();
    fetor::vm::writeAssembly(image, formatted);
    require(
        formatted.str() == output.str() && formatted.flags() == flags,
        "Assembly formatting must be independent of the caller's stream flags");
}

void checkControlInstructions() {
    using namespace fetor::vm;
    const Operand left = FrameSlot{0}, right = ConstantRef{"limit"};
    ProgramImage image;
    image.code.push_back(
        {"check",
         {
             Compare64{{8}, Comparison::SignedLessEqual, left, right},
             JumpIfNonzero{FrameSlot{8}, {"body"}},
             Jump{{"done"}},
         }});
    image.code.push_back({"body", {Jump{{"check"}}}});
    image.code.push_back({"done", {Halt{}}});
    image.constants.push_back({"limit", std::uint64_t{10}});
    image.data.push_back({"frame", 16});
    std::ostringstream output;
    writeAssembly(image, output);
    require(
        output.str().find("check:\n    sle64 [FP+8], [FP+0], (limit)\n"
                          "    jnz [FP+8], body\n    jmp done\nbody:\n"
                          "    jmp check\ndone:\n    hlt\n") !=
            std::string::npos,
        "Control flow must preserve labels, conditions and backward targets");
    require(instructionSize(image.code[0].instructions[0]) == 15 &&
                instructionSize(image.code[0].instructions[1]) == 10 &&
                instructionSize(image.code[0].instructions[2]) == 5,
            "Comparison and branch sizes must match the VM encoding");
}

void checkGrouping() {
    const auto flat = expression("1 + 2 + 3");
    const auto nested = expression("1 + (2 + 3)");
    const auto flatInstructions = instructions(flat),
               nestedInstructions = instructions(nested);
    const auto& flatLast = std::get<fetor::vm::Add64>(flatInstructions.at(2));
    const auto& nestedLast =
        std::get<fetor::vm::Add64>(nestedInstructions.at(2));
    require(std::get<fetor::vm::FrameSlot>(flatLast.left).offset == 0 &&
                std::get<fetor::vm::ConstantRef>(flatLast.right).name ==
                    "const_2" &&
                std::get<fetor::vm::ConstantRef>(nestedLast.left).name ==
                    "const_0" &&
                std::get<fetor::vm::FrameSlot>(nestedLast.right).offset == 0 &&
                flatLast.target.offset == 8 && nestedLast.target.offset == 8,
            "Lowering must preserve grouping and use distinct temporary slots");
}

void checkConstants() {
    const auto repeated = expression("42 + 0x2a + 0B101010");
    require(repeated.constants.size() == 1 &&
                std::get<std::uint64_t>(repeated.constants[0].value) == 42,
            "Equivalent constants must share a pool entry");
    const auto literal = expression("0XFFFFFFFFFFFFFFFF");
    require(std::get<std::uint64_t>(literal.constants.at(0).value) ==
                    std::numeric_limits<std::uint64_t>::max() &&
                literal.data.empty(),
            "A full 64-bit VM constant needs neither truncation nor a "
            "temporary slot");
    const auto result =
        std::get<fetor::vm::SetRV64>(instructions(literal).at(1));
    require(std::holds_alternative<fetor::vm::ConstantRef>(result.value),
            "A literal result can be loaded directly into RV");
    const auto decimal = expression("18446744073709551615");
    std::ostringstream output;
    fetor::vm::writeAssembly(decimal, output);
    require(output.str().find("dq 0xffffffffffffffff") != std::string::npos,
            "The server assembler requires hexadecimal for the full unsigned "
            "word range");
    auto overflow = compile(
        "function main() as int\n    18446744073709551616\nend function");
    const auto& errors = std::get<std::vector<fetor::AnalysisError>>(overflow);
    require(errors.size() == 1 && errors[0].sourceName == "codegen.fed" &&
                errors[0].location.line == 2 &&
                errors[0].location.column == 4 &&
                errors[0].message.find("64-bit VM value") != std::string::npos,
            "An unrepresentable VM constant must identify the literal, without "
            "a partial image");
}

void checkStageBoundary() {
    rejects("function main() as int 2 * 3 end function",
            "Unsupported binary operator");
    rejects("function main() as int ~1 end function",
            "Unsupported unary operator");
    rejects("function work() as int function main() as int work() end function",
            "Unsupported expression");
    rejects("function main(x as int) as int 1 end function", "main() as int");
    rejects("function main() as bool true end function", "main() as int");
    rejects("function other() as int 1 end function", "Entry function 'main'");
    rejects(
        "function main() as int 1 end function function other() as int 2 end "
        "function",
        "exactly one");
    rejects("function main() as int unknown end function", "Unknown variable");
}

void checkPrint() {
    auto result = compile(
        "function main() as int\n"
        "dim x as int\nx = 20 + 22;\nprint(x + (x = 3));\nprint(-x);\n"
        "print(true);\nprint(false);\nprint('x');\nprint('\xD0\x96');\n"
        "dim s as string\ns = \"a\\n\\t\\0\\\"\\\\\";\nprint(s);\n"
        "print(\"a\\n\\t\\0\\\"\\\\\");\nprint(\"\");\n0\nend function");
    require(std::holds_alternative<fetor::vm::ProgramImage>(result),
            "Print must accept scalar values, local variables and assignments");
    const auto& image = std::get<fetor::vm::ProgramImage>(result);
    std::vector<std::string> texts;
    for (const auto& constant : image.constants)
        if (const auto* text = std::get_if<std::string>(&constant.value))
            texts.push_back(*text);
    require(
        texts.size() == 2 && texts[0] == std::string("a\n\t\0\"\\", 6) &&
            texts[1].empty(),
        "Strings must decode escapes, preserve NUL and share constant storage");
    std::ostringstream output;
    fetor::vm::writeAssembly(image, output);
    for (const auto* mnemonic :
         {"outi64", "outbool", "outchar", "outtext", "neg64", "mov64"})
        require(output.str().find(mnemonic) != std::string::npos,
                std::string("Missing print support: ") + mnemonic);
    require(output.str().find("_bytes, 6") != std::string::npos,
            "Text descriptors must carry an address and an explicit UTF-8 byte "
            "length");
    rejects("function main() as int print(\"\\q\"); 0 end function",
            "Unsupported string escape");
    rejects("function main() as int dim x as int print(x); 0 end function",
            "before initialization");
    rejects("function main() as int print(1); end function",
            "without a result");
    const auto tooLarge = "function main() as int print(\"" +
                          std::string(65536, 'x') + "\"); 0 end function";
    rejects(tooLarge, "Constants bank");
}

void checkIntegerPrintFormats() {
    // Source literal suffixes/conversions are not implemented yet. Exercise the
    // backend's typed input directly for all integer kinds.
    for (const auto kind :
         {fetor::TypeKind::Byte, fetor::TypeKind::Int, fetor::TypeKind::UInt,
          fetor::TypeKind::Long, fetor::TypeKind::ULong}) {
        auto analysis =
            analyze("function main() as int print(42); 0 end function");
        auto& graph = analysis.functions.at(0);
        auto& execution =
            std::get<fetor::Execute>(graph.blocks.at(graph.entry).terminator);
        std::get<fetor::PrintValue>(execution.statement).value->type =
            fetor::Type{kind};
        auto result = fetor::generate(analysis);
        require(std::holds_alternative<fetor::vm::ProgramImage>(result),
                "Integer print generation failed");
        const auto& image = std::get<fetor::vm::ProgramImage>(result);
        const auto print =
            std::get<fetor::vm::Output>(instructions(image).at(1));
        const bool isSigned =
            kind == fetor::TypeKind::Int || kind == fetor::TypeKind::Long;
        require(print.format == (isSigned ? fetor::vm::OutputFormat::Signed
                                          : fetor::vm::OutputFormat::Unsigned),
                "Integer output must respect the operand's signedness");
    }
}

void checkFlow() {
    for (const std::string body : {
             "dim i as int i = 1; while i <= 10 print(i); i = i + 1; wend 0",
             "dim i as int i = 3; while i > 0 print(i); i = i - 1; wend i",
             "dim i as int i = 0; do i = i + 1; loop while i < 3\ni",
             "dim i as int i = 0; do i = i + 1; loop until i >= 3\ni",
             "while false print(99); wend 0",
             "if 1 != 2 then 1 else 2 end if",
             "while true if true then break end if wend 0",
             "dim i as int i = 0; while i < 3 dim i as int i = 5; print(i); "
             "break wend i",
             "while true while true break wend break wend 0",
             "while true if true then 42 end if break wend 0",
             "print(!false and true and (false or true)); 0",
             "dim x as int x = 0; print(false and ((x = 1) > 0)); print(true "
             "or ((x = 2) > 0)); x",
         }) {
        auto result =
            compile("function main() as int " + body + " end function");
        require(std::holds_alternative<fetor::vm::ProgramImage>(result),
                "Rejected flow: " + body);
        const auto& image = std::get<fetor::vm::ProgramImage>(result);
        std::set<std::string> labels;
        for (const auto& fragment : image.code)
            require(labels.insert(fragment.name).second,
                    "Generated duplicate code labels");
        for (const auto& instruction : instructions(image)) {
            if (const auto* jump = std::get_if<fetor::vm::Jump>(&instruction))
                require(labels.count(jump->target.name),
                        "Jump target must be emitted");
            if (const auto* branch =
                    std::get_if<fetor::vm::JumpIfNonzero>(&instruction))
                require(labels.count(branch->target.name),
                        "Branch target must be emitted");
        }
    }
    rejects("function main() as int print(\"a\" == \"a\"); 0 end function",
            "String comparisons");
}

void checkBlockOrder() {
    auto analysis = analyze(
        "function main() as int dim x as int x = 20 + 22; x end function");
    auto& graph = analysis.functions.at(0);
    const auto reversed = [&](fetor::BlockId id) {
        return graph.blocks.size() - 1 - id;
    };
    std::reverse(graph.blocks.begin(), graph.blocks.end());
    graph.entry = reversed(graph.entry);
    for (auto& block : graph.blocks)
        if (auto* execution = std::get_if<fetor::Execute>(&block.terminator))
            execution->target = reversed(execution->target);
    const auto result = fetor::generate(analysis);
    require(std::holds_alternative<fetor::vm::ProgramImage>(result),
            "Local allocation must not depend on block order");
    const auto& image = std::get<fetor::vm::ProgramImage>(result);
    const auto& jump =
        std::get<fetor::vm::Jump>(image.code.at(0).instructions.at(1));
    require(jump.target.name == "main_b" + std::to_string(graph.entry),
            "Prologue must jump to the actual CFG entry");
}

void checkCodeLimit() {
    // 5-byte prologue, 4368 15-byte additions, 6-byte result, 1-byte halt.
    std::string chain = "1";
    for (int i = 0; i < 4368; ++i) chain += "+1";
    const auto image = expression(chain);
    require(image.constants.size() == 1 && image.data.at(0).bytes == 4368 * 8,
            "The last fitting expression must retain its complete frame");
    rejects("function main() as int " + chain + "+1 end function", "Code bank");
    std::string boundary = "x";
    for (int i = 0; i < 4364; ++i) boundary += "+1";
    // Exactly 65536 bytes would put the final hlt at 0xffff, where the server
    // cannot decode it. Reserving the last byte must reject this image.
    rejects(
        "function main() as int print(0); print(0); -0; -0; dim x as int x = "
        "0; " +
            boundary + " end function",
        "Code bank");
}

}  // namespace

int main() {
    try {
        checkListing();
        checkControlInstructions();
        checkGrouping();
        checkConstants();
        checkStageBoundary();
        checkPrint();
        checkIntegerPrintFormats();
        checkFlow();
        checkBlockOrder();
        checkCodeLimit();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
