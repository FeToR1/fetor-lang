#include <algorithm>
#include <iostream>

#include "compiler_fixture.h"
#include "fetor/dot.h"

namespace {
using namespace fetor;
using namespace fetor::test;

AnalysisResult analyzeSource(const std::string& source) {
    std::vector<SourceFile> files;
    files.push_back(parseSource(
        "test.fed",
        source + "\ndeclare function print(value as PrintArg, newline as bool "
                 "= true) as int lib \"libfed.asm\""));
    return analyze(std::move(files));
}

void checkLanguage() {
    const auto examples =
        analyzeExamples({"examples/basics.fed", "examples/arrays.fed",
                         "examples/control_flow.fed", "examples/io.fed"});
    require(examples.errors.empty(), "The language examples must type-check");
    const auto& file = examples.files.front();
    std::ostringstream graphs;
    writeDot(*file.tree, graphs);
    writeDot(examples.functions.front(), graphs);
    writeDot(examples.callGraph, graphs);
    const auto dot = graphs.str();
    require(dot.find("scalarDemo") != std::string::npos &&
                dot.find("firstRow") != std::string::npos,
            "DOT lost functions from the AST or call graph");

    struct ErrorCase {
        const char* body;
        const char* diagnostic;
    };
    for (
        const auto& test : {
            ErrorCase{"if true then 1 end if", "may finish without a result"},
            {"dim x as int if flag then x = 1; end if x",
             "before initialization"},
            {"dim x as int flag and ((x = 1) > 0); x", "before initialization"},
            {"dim x as int x = 1; if flag then dim x as int print(x); end if x",
             "before initialization"},
            {"dim x as int x = true; x", "Type mismatch in assignment"},
            {"dim x as int x = 1; print(x, x); x", "bool"},
            {"dim a as int(,) a = array(3); 0", "dimension count"},
            {"(1 = 2) = 3; 0", "Assignment target"},
        }) {
        const auto result = analyzeSource(
            std::string("function f(flag as bool) as int ") + test.body +
            " end function function valid() as int 0 end function");
        require(
            result.functions.size() == 1 &&
                result.functions.front().function->name == "valid" &&
                std::any_of(result.errors.begin(), result.errors.end(),
                            [&](const auto& error) {
                                return error.sourceName == "test.fed" &&
                                       error.location.line == 1 &&
                                       error.message.find(test.diagnostic) !=
                                           std::string::npos;
                            }),
            std::string("Expected diagnostic: ") + test.diagnostic + " in " +
                test.body);
    }
}

std::size_t codeSize(const vm::Program& program) {
    std::size_t bytes = 0;
    for (const auto& fragment : program.code)
        for (const auto& instruction : fragment.instructions)
            bytes += vm::instructionSize(instruction);
    return bytes;
}

void checkExternalCalls() {
    const auto source = analyzeSource(R"(
declare function read() as InputLine lib "libfed.asm" alias "input"
declare function echo(value as PrintArg, newline as bool = true) as int lib "libfed.asm" alias "print"
declare function helper(value as int = 3) as int lib "other.asm"
function main() as int
    dim small as byte
    small = read();
    echo(small);
    helper()
end function
)");
    const auto program = compile(source, true);
    const auto assembly = listing(program);
    require(program.libraries.size() == 2 &&
                assembly.find("    call input\n") != std::string::npos &&
                assembly.find("    parsebyte ") != std::string::npos &&
                assembly.find("    call print\n    drop 24\n") !=
                    std::string::npos &&
                assembly.find("    call helper\n    drop 8\n") !=
                    std::string::npos &&
                assembly.find("\ninput:") == std::string::npos,
            "External calls must use their symbols, defaults and ABI without "
            "emitting bodies");

    const auto ambiguous = analyzeSource(
        "declare function read() as InputLine lib \"libfed.asm\"\n"
        "function main() as int print(read()); 0 end function");
    require(ambiguous.errors.size() == 1 &&
                ambiguous.errors.front().message.find("typed context") !=
                    std::string::npos,
            "Reading without a scalar context must be diagnosed");

    const auto collision = analyzeSource(
        "declare function f() as int lib \"other.asm\" alias \"start\"\n"
        "function main() as int f() end function");
    const auto rejected = generate(collision);
    require(std::holds_alternative<std::vector<AnalysisError>>(rejected),
            "An import must not resolve to a generated label");
}

void checkCodegen() {
    const auto repl =
        analyzeExamples({"examples/main.fed", "examples/fibonacci.fed"});
    const auto raw = compile(repl, false);
    auto optimized = compile(repl, true);
    const auto assembly = listing(optimized);
    for (const auto* text :
         {"    call repl_entry", "    call fib_entry",
          "    call fibOnArrays_entry", "    call input", "    parsei32",
          "    allocarray", "[section name=fetor_debug]"})
        require(assembly.find(text) != std::string::npos,
                std::string("REPL listing lost ") + text);
    require(codeSize(optimized) < codeSize(raw) &&
                optimized.code.size() == raw.code.size() &&
                optimized.constants.size() == raw.constants.size(),
            "Fallthrough optimization must preserve labels and constants");
    for (std::size_t i = 0; i < raw.code.size(); ++i) {
        const auto& before = raw.code[i];
        const auto& after = optimized.code[i];
        require(before.name == after.name, "Optimization removed a code label");
        const auto count = after.instructions.size();
        require(
            before.instructions.size() >= count &&
                std::equal(after.instructions.begin(), after.instructions.end(),
                           before.instructions.begin(),
                           [](const auto& a, const auto& b) {
                               return a.data.index() == b.data.index();
                           }),
            "Optimization changed a remaining instruction");
        if (before.instructions.size() == count) continue;
        const auto* jump =
            std::get_if<vm::Jump>(&before.instructions.back().data);
        require(before.instructions.size() == count + 1 &&
                    i + 1 < raw.code.size() && jump &&
                    jump->target.name == raw.code[i + 1].name,
                "Only a terminal jump to the next fragment can be removed");
    }
    vm::optimize(optimized);
    require(listing(optimized) == assembly, "Optimization must be idempotent");

    for (const auto* name :
         {"examples/debug/main.fed", "examples/debug/flow.fed",
          "examples/debug/input.fed"})
        compile(analyzeExamples({name}), true);

    const auto oversized = analyzeSource(
        "function main() as int if false then print(\"" +
        std::string(vm::bankSize, 'x') + "\"); end if 0 end function");
    for (const bool optimize : {false, true}) {
        const auto result = generate(oversized, optimize);
        const auto* errors = std::get_if<std::vector<AnalysisError>>(&result);
        require(errors && !errors->empty() &&
                    errors->front().message.find("Constants bank") !=
                        std::string::npos,
                "Even conditional constants must fit in their bank");
    }
}
}  // namespace

int main() {
    try {
        checkLanguage();
        checkExternalCalls();
        checkCodegen();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
