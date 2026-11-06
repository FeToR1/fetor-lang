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

#include "fetor/ir.h"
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
    return fetor::generate(analyze(source), false);
}

std::vector<fetor::vm::InstructionData> instructions(
    const fetor::vm::Program& image) {
    std::vector<fetor::vm::InstructionData> result;
    for (const auto& fragment : image.code)
        for (const auto& instruction : fragment.instructions)
            result.push_back(instruction.data);
    return result;
}

fetor::vm::Program expression(const std::string& expression) {
    auto result =
        compile("function main() as int " + expression + " end function");
    require(std::holds_alternative<fetor::vm::Program>(result),
            "Rejected supported expression: " + expression.substr(0, 80));
    return std::get<fetor::vm::Program>(std::move(result));
}

template <typename Instruction>
Instruction instruction(const fetor::vm::Program& image,
                        std::size_t index = 0) {
    for (const auto& fragment : image.code)
        for (const auto& value : fragment.instructions)
            if (const auto* result = std::get_if<Instruction>(&value.data))
                if (index-- == 0) return *result;
    throw std::runtime_error("Missing generated instruction");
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
    auto image = expression("20 + 22");
    // Check instruction formatting independently of metadata.
    image.debug = {};
    std::ostringstream output;
    fetor::vm::writeAssembly(image, output);
    require(output.str() ==
                "[section name=program, bank=Code, start=0]\n"
                "start:\n"
                "    init\n"
                "    call main_entry\n"
                "    hlt\n"
                "main_entry:\n"
                "    enter 16\n"
                "    jmp main_b0\n"
                "main_b0:\n"
                "    add64 [FP+0], (const_0), (const_1)\n"
                "    casti32 [FP+8], [FP+0]\n"
                "    setrv64 [FP+8]\n"
                "    ret\n"
                "main_end:\n"
                "\n[section name=literals, bank=Constants, start=0]\n"
                "const_0: dq 0x14\n"
                "const_1: dq 0x16\n"
                "\n[section name=variables, bank=Data, start=0]\n"
                "memory: resb 65536\n",
            "Unexpected assembly for 20 + 22");
    std::uint32_t size = 0;
    for (const auto& instruction : instructions(image))
        size += fetor::vm::instructionSize(instruction);
    require(size == 49 && instruction<fetor::vm::Enter>(image).bytes == 16,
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
    Program image;
    image.code.push_back(
        {"check",
         {
             {Compare64{{8}, Comparison::SignedLessEqual, left, right}, {}},
             {JumpIfNonzero{FrameSlot{8}, {"body"}}, {}},
             {Jump{{"done"}}, {}},
         }});
    image.code.push_back({"body", {{Jump{{"check"}}, {}}}});
    image.code.push_back({"done", {{Halt{}, {}}}});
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

void checkOptimization() {
    using namespace fetor::vm;
    const fetor::SourceOrigin origin{"flow.fed", {8, 2}};
    Program program;
    program.code = {
        {"entry",
         {{JumpIfNonzero{FrameSlot{0}, {"body"}}, origin},
          {Jump{{"alias"}}, origin}}},
        {"alias", {}},
        {"body", {{Jump{{"entry"}}, origin}}},
    };
    std::ostringstream raw;
    writeAssembly(program, raw);
    require(raw.str().find("jmp alias") != std::string::npos,
            "Printing must not silently optimize IR");

    optimize(program);
    require(program.code.size() == 3 && program.code[0].name == "entry" &&
                program.code[0].instructions.size() == 1 &&
                program.code[1].name == "alias" &&
                program.code[1].instructions.empty() &&
                program.code[2].name == "body" &&
                program.code[2].instructions.size() == 1 &&
                std::get<JumpIfNonzero>(program.code[0].instructions[0].data)
                        .target.name == "body" &&
                std::get<Jump>(program.code[2].instructions[0].data)
                        .target.name == "entry",
            "Only the jump to the next fragment may change; labels and other "
            "targets must remain intact");
    require(std::holds_alternative<JumpIfNonzero>(
                program.code.front().instructions.front().data) &&
                std::holds_alternative<Jump>(
                    program.code.back().instructions.back().data),
            "Optimization must preserve conditional/backward control flow");
    require(program.code.front().instructions.front().origin.location.line == 8,
            "Optimization must preserve source origins");

    std::ostringstream once, twice;
    writeAssembly(program, once);
    optimize(program);
    writeAssembly(program, twice);
    require(once.str() == twice.str(), "Optimization must be idempotent");
}

void checkGrouping() {
    const auto flat = expression("1 + 2 + 3");
    const auto nested = expression("1 + (2 + 3)");
    const auto flatLast = instruction<fetor::vm::Arithmetic64>(flat, 1);
    const auto nestedLast = instruction<fetor::vm::Arithmetic64>(nested, 1);
    require(std::get<fetor::vm::FrameSlot>(flatLast.left).offset == 8 &&
                std::get<fetor::vm::ConstantRef>(flatLast.right).name ==
                    "const_2" &&
                std::get<fetor::vm::ConstantRef>(nestedLast.left).name ==
                    "const_0" &&
                std::get<fetor::vm::FrameSlot>(nestedLast.right).offset == 8 &&
                flatLast.target.offset == 16 && nestedLast.target.offset == 16,
            "Lowering must preserve grouping and use distinct temporary slots");
}

void checkConstants() {
    const auto repeated = expression("42 + 0x2a + 0B101010");
    require(repeated.constants.size() == 1 &&
                std::get<std::uint64_t>(repeated.constants[0].value) == 42,
            "Equivalent constants must share a pool entry");
    const auto literal = expression("print(0XFFFFFFFFFFFFFFFF); 0");
    require(std::get<std::uint64_t>(literal.constants.at(0).value) ==
                    std::numeric_limits<std::uint64_t>::max() &&
                instruction<fetor::vm::Enter>(literal).bytes == 0,
            "A full 64-bit VM constant needs neither truncation nor a "
            "temporary slot");
    const auto result = instruction<fetor::vm::SetRV64>(literal);
    require(std::holds_alternative<fetor::vm::ConstantRef>(result.value),
            "A literal result can be loaded directly into RV");
    const auto decimal = expression("print(18446744073709551615U); 0");
    std::ostringstream output;
    fetor::vm::writeAssembly(decimal, output);
    require(output.str().find("dq 0xffffffffffffffff") != std::string::npos,
            "The server assembler requires hexadecimal for the full unsigned "
            "word range");
}

void checkStageBoundary() {
    rejects("function work() as int function main() as int work() end function",
            "has no definition");
    rejects("function main(x as int) as int 1 end function", "main() as int");
    rejects("function main() as bool true end function", "main() as int");
    rejects("function other() as int 1 end function", "Entry function 'main'");
    rejects("function main() as int unknown end function", "Unknown variable");
}

void checkPrint() {
    auto result = compile(
        "function main() as int\n"
        "dim x as int\nx = 20 + 22;\nprint(x + (x = 3));\nprint(-x);\n"
        "print(true);\nprint(false);\nprint('x');\nprint('\xD0\x96');\n"
        "dim s as string\ns = \"a\\n\\t\\0\\\"\\\\\";\nprint(s);\n"
        "print(\"a\\n\\t\\0\\\"\\\\\");\nprint(\"\");\n0\nend function");
    require(std::holds_alternative<fetor::vm::Program>(result),
            "Print must accept scalar values, local variables and assignments");
    const auto& image = std::get<fetor::vm::Program>(result);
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

    const auto prompts = compile(
        "function main() as int print(\"< \", false); dim x as int x = "
        "input(); "
        "print(\"> \", false); print(x); 0 end function");
    require(std::holds_alternative<fetor::vm::Program>(prompts),
            "Inline prompts and input must compile together");
    using F = fetor::vm::OutputFormat;
    std::vector<F> formats;
    for (const auto& value :
         instructions(std::get<fetor::vm::Program>(prompts)))
        if (const auto* output = std::get_if<fetor::vm::Output>(&value))
            formats.push_back(output->format);
    require(formats == std::vector<F>{F::Text, F::Text, F::Signed, F::Byte},
            "false must omit newlines and ordinary print must retain one");
    const auto dynamic = compile(
        "function main() as int print(42, line()); 0 end function "
        "function line() as bool true end function");
    require(std::holds_alternative<fetor::vm::Program>(dynamic),
            "A computed newline argument must compile and include its callee");
    instruction<fetor::vm::JumpIfNonzero>(
        std::get<fetor::vm::Program>(dynamic));
    rejects("function main() as int print(input(), false); 0 end function",
            "Cannot infer type of input");
}

void checkIntegerPrintFormats() {
    for (const auto kind :
         {fetor::TypeKind::Byte, fetor::TypeKind::Int, fetor::TypeKind::UInt,
          fetor::TypeKind::Long, fetor::TypeKind::ULong}) {
        auto result = compile(std::string("function main() as int dim x as ") +
                              fetor::spelling(kind) +
                              " x = 42; print(x); 0 end function");
        require(std::holds_alternative<fetor::vm::Program>(result),
                "Integer print generation failed");
        const auto& image = std::get<fetor::vm::Program>(result);
        const auto print = instruction<fetor::vm::Output>(image);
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
        require(std::holds_alternative<fetor::vm::Program>(result),
                "Rejected flow: " + body);
        const auto& image = std::get<fetor::vm::Program>(result);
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
    const auto result = fetor::generate(analysis, false);
    require(std::holds_alternative<fetor::vm::Program>(result),
            "Local allocation must not depend on block order");
    const auto& image = std::get<fetor::vm::Program>(result);
    const auto jump = instruction<fetor::vm::Jump>(image);
    require(jump.target.name == "main_b" + std::to_string(graph.entry),
            "Prologue must jump to the actual CFG entry");
}

void checkCalls() {
    auto result = compile(
        "function main() as int print(sum(20, 22)); sum(1, 2) end function "
        "function sum(a as int, b as int) as int a + b end function "
        "function unused(data as int()) as int data(0) end function");
    require(std::holds_alternative<fetor::vm::Program>(result),
            "Scalar calls must compile");
    const auto& image = std::get<fetor::vm::Program>(result);
    std::size_t calls = 0, results = 0, pushes = 0, drops = 0, halts = 0;
    bool firstParameter = false, secondParameter = false;
    for (const auto& fragment : image.code)
        require(fragment.name != "unused_entry",
                "Unreachable functions must not be emitted");
    for (const auto& value : instructions(image)) {
        if (std::holds_alternative<fetor::vm::Call>(value)) ++calls;
        if (std::holds_alternative<fetor::vm::GetRV64>(value)) ++results;
        if (std::holds_alternative<fetor::vm::Push64>(value)) ++pushes;
        if (std::holds_alternative<fetor::vm::Halt>(value)) ++halts;
        if (const auto* drop = std::get_if<fetor::vm::Drop>(&value)) {
            ++drops;
            require(drop->bytes == 16,
                    "Caller must discard precisely its arguments");
        }
        if (const auto* copy = std::get_if<fetor::vm::Move64>(&value))
            if (const auto* source =
                    std::get_if<fetor::vm::FrameSlot>(&copy->value)) {
                firstParameter |= source->offset == -24;
                secondParameter |= source->offset == -16;
            }
    }
    require(calls == 3 && results == 2 && pushes == 4 && drops == 2 &&
                halts == 1 && firstParameter && secondParameter,
            "Calls must preserve parameters, capture RV and return to a single "
            "bootstrap halt");
    auto sharedResult = compile(
        "function main() as int helper() + 42 end function function helper() "
        "as int 42 end function");
    require(
        std::holds_alternative<fetor::vm::Program>(sharedResult) &&
            std::get<fetor::vm::Program>(sharedResult).constants.size() == 1,
        "Functions must share one constant pool");
    auto recursive = compile(
        "function main() as int fib(6) end function function fib(n as int) as "
        "int if n < 2 then n end if fib(n - 1) + fib(n - 2) end function");
    require(std::holds_alternative<fetor::vm::Program>(recursive),
            "Recursion must compile without duplicating definitions");
    const auto& recursiveImage = std::get<fetor::vm::Program>(recursive);
    require(
        std::count_if(recursiveImage.code.begin(), recursiveImage.code.end(),
                      [](const auto& fragment) {
                          return fragment.name == "fib_entry";
                      }) == 1,
        "A recursive definition must be emitted exactly once");
    require(fetor::vm::instructionSize(fetor::vm::GetRV64{{0}}) == 6 &&
                fetor::vm::instructionSize(
                    fetor::vm::Push64{fetor::vm::FrameSlot{0}}) == 6 &&
                fetor::vm::instructionSize(fetor::vm::Drop{16}) == 5,
            "Argument and result instructions must match the VM encoding");
}

void checkInputAndArithmetic() {
    for (const std::string type :
         {"bool", "byte", "int", "uint", "long", "ulong", "char", "string"}) {
        auto result = compile("function main() as int dim x as " + type +
                              " x = input(); print(x); 0 end function");
        require(std::holds_alternative<fetor::vm::Program>(result),
                "Typed input must compile for " + type);
        const auto& image = std::get<fetor::vm::Program>(result);
        const auto read = instruction<fetor::vm::ParseInput>(image);
        instruction<fetor::vm::ReadLine>(image);
        const auto expected =
            type == "int"      ? fetor::vm::InputFormat::Signed32
            : type == "uint"   ? fetor::vm::InputFormat::Unsigned32
            : type == "long"   ? fetor::vm::InputFormat::Signed
            : type == "byte"   ? fetor::vm::InputFormat::Byte
            : type == "bool"   ? fetor::vm::InputFormat::Boolean
            : type == "char"   ? fetor::vm::InputFormat::Character
            : type == "string" ? fetor::vm::InputFormat::Text
                               : fetor::vm::InputFormat::Unsigned;
        require(
            read.format == expected && fetor::vm::instructionSize(read) == 6,
            "Input must use the inferred type and the VM operand encoding");
        const auto code = instructions(image);
        const auto position =
            std::find_if(code.begin(), code.end(), [](const auto& data) {
                return std::holds_alternative<fetor::vm::ReadLine>(data);
            });
        require(
            position != code.end() && position + 1 != code.end() &&
                std::holds_alternative<fetor::vm::ParseInput>(*(position + 1)),
            "Input must read the line before parsing at a separate PC");
    }
    auto result = compile(
        "function main() as int print((input() + input()) * 5); print(\"a\" == "
        "\"a\" == true); 0 end function");
    require(std::holds_alternative<fetor::vm::Program>(result),
            "Inferred arithmetic and text equality must compile");
    const auto& image = std::get<fetor::vm::Program>(result);
    require(instruction<fetor::vm::ParseInput>(image).format ==
                    fetor::vm::InputFormat::Signed32 &&
                instruction<fetor::vm::ParseInput>(image, 1).format ==
                    fetor::vm::InputFormat::Signed32 &&
                instruction<fetor::vm::Compare64>(image).comparison ==
                    fetor::vm::Comparison::TextEqual &&
                instruction<fetor::vm::Compare64>(image, 1).comparison ==
                    fetor::vm::Comparison::Equal,
            "Context must reach nested inputs, and comparison chains must use "
            "the intermediate result type");
    for (const auto expression :
         {"2 * 3", "-7 / 3", "-7 // 3", "-7 % 3", "~1", "5 & 3", "5 | 3",
          "5 ^ 3", "1 << 5", "-8 >> 2"})
        require(std::holds_alternative<fetor::vm::Program>(
                    compile("function main() as int " +
                            std::string(expression) + " end function")),
                "Every integer operator must compile");
    rejects("function main() as int print(input()); 0 end function",
            "Cannot infer type of input");
}

void checkCodeLimit() {
    // Bootstrap (7), enter (5), entry jump (5), additions + normalization (25),
    // result (6), ret (1). These tests inspect unoptimized generation.
    constexpr auto additions = (fetor::vm::codeCapacity - 24) / 25;
    std::string chain = "1";
    for (unsigned i = 0; i < additions; ++i) chain += "+1";
    const auto image = expression(chain);
    require(image.constants.size() == 1 &&
                instruction<fetor::vm::Enter>(image).bytes == additions * 16,
            "The last fitting expression must retain its complete frame");
    rejects("function main() as int " + chain + "+1 end function", "Code bank");
    std::string boundary = "1";
    for (unsigned i = 0; i < additions - 1; ++i) boundary += "+1";
    // Exactly 65536 bytes would put the final ret at 0xffff, where the server
    // cannot decode it. Reserving the last byte must reject this image.
    rejects(
        "function main() as int dim x as int dim y as int dim z as int "
        "print(0, false); print(0, false); " +
            boundary + " end function",
        "Code bank");
}

void checkIntegerLowering() {
    using namespace fetor::vm;
    const auto mixed = expression("print(-1 < 1U); 0");
    require(
        instruction<Compare64>(mixed).comparison == Comparison::UnsignedLess &&
            instruction<ConvertInteger>(mixed, 1).format ==
                IntegerFormat::Unsigned32,
        "Mixed signed/unsigned comparison must convert before comparing");
    const auto shift = expression("1 << 31");
    instruction<CheckShift32>(shift);
    require(
        instruction<ConvertInteger>(shift).format == IntegerFormat::Signed32,
        "Int shifts need a 32-bit count check and result normalization");
    const auto wide = instructions(expression("print(1L << 32); 0"));
    require(std::none_of(wide.begin(), wide.end(),
                         [](const auto& node) {
                             return std::holds_alternative<CheckShift32>(node);
                         }),
            "Long shifts must retain their 64-bit count range");
    const auto narrow = expression("dim b as byte b = 300; b");
    require(instruction<ConvertInteger>(narrow).format == IntegerFormat::Byte,
            "Assignment must narrow the value before storing it");
}

void checkArrays() {
    const auto result = compile(
        "function main() as int dim a as int(,) a = array(3, 4); "
        "a(1, 2) = 7; print(a); a(1, 2) end function");
    require(std::holds_alternative<fetor::vm::Program>(result),
            "Array allocation, reads, writes and printing must compile");
    const auto& image = std::get<fetor::vm::Program>(result);
    require(instruction<fetor::vm::AllocateArray>(image).rank == 2 &&
                instruction<fetor::vm::ArrayAddress>(image).rank == 2,
            "Array operations must retain their rank");
    std::ostringstream text;
    fetor::vm::writeAssembly(image, text);
    require(text.str().find("[[FP+") != std::string::npos &&
                text.str().find("arraylen") != std::string::npos,
            "Elements must use indirect addressing and shape-aware printing");
    const auto returned = compile(
        "function make() as int() array(3) end function "
        "function main() as int dim a as int() a = make(); a(0) end function");
    require(std::holds_alternative<fetor::vm::Program>(returned),
            "Arrays must pass through the existing call ABI");
}

}  // namespace

int main() {
    try {
        checkListing();
        checkControlInstructions();
        checkOptimization();
        checkGrouping();
        checkConstants();
        checkStageBoundary();
        checkPrint();
        checkIntegerPrintFormats();
        checkFlow();
        checkBlockOrder();
        checkCalls();
        checkInputAndArithmetic();
        checkIntegerLowering();
        checkArrays();
        checkCodeLimit();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
