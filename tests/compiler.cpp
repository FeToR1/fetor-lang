#include <algorithm>
#include <iostream>

#include "compiler_fixture.h"
#include "fetor/dot.h"

namespace {
using namespace fetor;
using namespace fetor::test;

void checkLanguage() {
    const auto examples = analyzeFiles(
        {"examples/basics.fed", "examples/arrays.fed",
         "examples/control_flow.fed", "examples/io.fed", "vm/io.fed"});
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
}

void checkDiagnostics() {
    constexpr auto file = "tests/fixtures/invalid.fed";
    const auto rejected = analyzeFiles({file, "vm/io.fed"});
    for (const auto& [message, count] : {
             std::pair{"may finish without a result", 1},
             {"before initialization", 3},
             {"Type mismatch in assignment", 1},
             {"expected bool, got int", 1},
             {"dimension count", 1},
             {"Assignment target", 1},
             {"must match the inherited signature", 1},
             {"expects 1 arguments", 1},
             {"is private", 1},
             {"Inheritance cycle", 1},
             {"expects 1 type arguments", 1},
             {"cannot return a value", 1},
             {"typed context", 2},
             {"Cannot infer type of input()", 1},
             {"requires a built-in scalar type or an array of one", 1},
             {"Conflicting type arguments inferred", 1},
         }) {
        const auto actual = std::count_if(
            rejected.errors.begin(), rejected.errors.end(),
            [&, expectedMessage = message](const AnalysisError& error) {
                return error.sourceName == file &&
                       error.message.find(expectedMessage) != std::string::npos;
            });
        require(actual == count,
                std::string("Expected diagnostic: ") + message);
    }
    require(
        std::any_of(rejected.functions.begin(), rejected.functions.end(),
                    [](const FunctionCFG& graph) {
                        return graph.function->name == "valid";
                    }),
        "An independent function must survive errors elsewhere in the source");
}

std::size_t codeSize(const vm::Program& program) {
    std::size_t bytes = 0;
    for (const auto& fragment : program.code)
        for (const auto& instruction : fragment.instructions)
            bytes += vm::instructionSize(instruction);
    return bytes;
}

void checkExternalCalls() {
    const auto source = analyzeFiles({"tests/fixtures/externals.fed"});
    const auto program = compile(source, true);
    const auto assembly = listing(program);
    require(program.libraries.size() == 2 &&
                assembly.find("    call input\n    drop 8\n") !=
                    std::string::npos &&
                assembly.find(": dq 0x106\n") != std::string::npos &&
                assembly.find("    parsebyte ") == std::string::npos &&
                assembly.find("    call print\n    drop 24\n") !=
                    std::string::npos &&
                assembly.find("    call helper\n    drop 8\n") !=
                    std::string::npos &&
                assembly.find("\ninput:") == std::string::npos,
            "External calls must use their symbols, defaults and ABI without "
            "emitting bodies");

    const auto collision =
        analyzeFiles({"tests/fixtures/external_collision.fed"});
    const auto rejected = generate(collision);
    require(std::holds_alternative<std::vector<AnalysisError>>(rejected),
            "An import must not resolve to a generated label");
}

void checkClasses() {
    const auto example = analyzeFiles({"examples/classes.fed", "vm/io.fed"});
    const auto program = compile(example, true);
    const auto assembly = listing(program);
    require(program.methodTables.size() == 1,
            "The same type shares a method table");
    const auto& table = program.methodTables.front();
    require(
        table.type.toString() == "Truck{int}" && table.fields.size() == 2 &&
            table.fields[0].name == "id" &&
            table.fields[1].name == "capacity" && table.methods.size() == 2 &&
            assembly.find("vcall ") != std::string::npos &&
            assembly.find("allocobj ") != std::string::npos &&
            assembly.find("fieldaddr ") != std::string::npos,
        "The specialized layout and dispatch must keep the inherited slots");

    const auto nested = analyzeFiles({"tests/fixtures/nested_types.fed"});
    const auto nestedProgram = compile(nested, true);
    require(nestedProgram.methodTables.size() == 2 &&
                listing(nestedProgram).find("sar64 ") != std::string::npos,
            "Nested type arguments and right shifts must both compile");
}

void checkLiterals() {
    const auto invalid =
        parse(readSource("tests/fixtures/invalid_string_escape.fed"));
    require(!invalid.tree && invalid.errors.size() == 1 &&
                invalid.errors.front().line == 2 &&
                invalid.errors.front().message == "Unsupported string escape",
            "The frontend must diagnose escapes in unused functions");

    const auto program =
        compile(analyzeFiles({"tests/fixtures/literal_defaults.fed"}), true);
    require(std::any_of(program.constants.begin(), program.constants.end(),
                        [](const auto& constant) {
                            return constant.value ==
                                   vm::ConstantValue{std::string{"a\0\n", 3}};
                        }),
            "Default string arguments must keep their decoded bytes");
}

void checkInvariants() {
    const Type integer{TypeKind::Int};
    const auto array = integer.withOuterArrays({1, 2});
    require(array.outerRank() == 2 && array.elementType().outerRank() == 1 &&
                array.baseType() == integer,
            "Array ranks must retain inner-to-outer order");
    try {
        integer.withOuterArrays({0});
        require(false, "Type must reject a zero array rank");
    } catch (const std::invalid_argument&) {
    }

    std::vector<SourceFile> files;
    files.push_back(parseFile("tests/fixtures/ast_validation.fed"));
    auto& statements = files.front().tree->functions.front()->body->statements;
    auto& call = dynamic_cast<Expression&>(*statements.front());
    std::get<ApplyExpr>(call.data).arguments.push_back(nullptr);
    statements.push_back(nullptr);
    const auto invalid = analyze(std::move(files));
    require(invalid.errors.size() == 2 &&
                invalid.errors.front().location.line == 2 &&
                invalid.errors.front().message == "Missing child in AST" &&
                invalid.errors.back().message == "Missing child in AST",
            "Analysis must diagnose missing AST operands and statements");

    vm::Program invalidIR;
    invalidIR.code.push_back({"entry", {{vm::Jump{{"missing"}}, {}, {}, {}}}});
    std::ostringstream listing;
    try {
        vm::writeAssembly(invalidIR, listing);
        require(false, "Assembly must reject an unresolved jump");
    } catch (const std::logic_error&) {
        require(listing.str().empty(),
                "Invalid IR must leave the output empty");
    }
}

void checkGenericDefaults() {
    constexpr auto base = "tests/fixtures/generic_default_base.fed";
    const auto integer =
        analyzeFiles({base, "tests/fixtures/generic_default_int.fed"});
    require(
        listing(compile(integer, true)).find("    vcall ") != std::string::npos,
        "An inherited generic default must pass through virtual dispatch");
    const auto boolean =
        analyzeFiles({base, "tests/fixtures/generic_default_bool.fed"});
    require(
        std::any_of(boolean.errors.begin(), boolean.errors.end(),
                    [](const auto& error) {
                        return error.message ==
                               "Default value must match the parameter type";
                    }),
        "Generic defaults must be checked after type substitution");
}

void checkCodegen() {
    const auto repl = analyzeFiles(
        {"examples/repl.fed", "examples/fibonacci.fed", "vm/io.fed"});
    const auto raw = compile(repl, false);
    auto optimized = compile(repl, true);
    const auto assembly = listing(optimized);
    for (const auto* text :
         {"    call main_entry", "    call fib_entry",
          "    call fibOnArrays_entry", "    call input", "    call print",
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
        compile(analyzeFiles({name, "vm/io.fed"}), true);

    constexpr auto fixture = "tests/fixtures/constant_capacity.fed";
    auto oversizedSource = readSource(fixture);
    const auto emptyLiteral = oversizedSource.find("\"\"");
    require(emptyLiteral != std::string::npos,
            "Expected empty string in capacity fixture");
    oversizedSource.insert(emptyLiteral + 1, vm::bankSize, 'x');
    std::vector<SourceFile> files;
    files.push_back(parseSource(fixture, oversizedSource));
    const auto oversized = analyze(std::move(files));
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
        checkDiagnostics();
        checkExternalCalls();
        checkClasses();
        checkLiterals();
        checkInvariants();
        checkGenericDefaults();
        checkCodegen();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
