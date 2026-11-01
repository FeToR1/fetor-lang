#include "initialization.h"

#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "fetor/cfg.h"
#include "fetor/parse.h"

namespace {

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

fetor::SourceFile parse(const std::string& name, const std::string& source) {
    auto parsed = fetor::parse(source);
    require(parsed.tree && parsed.errors.empty(), "Cannot parse: " + source);
    return {name, std::move(parsed.tree)};
}

fetor::AnalysisResult analyzeBody(const std::string& body) {
    std::vector<fetor::SourceFile> files;
    files.push_back(parse("initialization.fed",
                          "function f(flag as bool, data as int()) as int " +
                              body + " end function"));
    files.push_back(parse("external.fed",
                          "function use(x as int) as int function sink(a as "
                          "int, b as int) as int"));
    return fetor::analyze(std::move(files));
}

void checkInitialized() {
    for (const std::string body : {
             "dim unused as int 0",
             "dim x as int x = 1; x",
             "dim x, y as int x = y = 1; x + y",
             "dim x, y as int x = (y = 1) + y; x",
             "dim x as int if flag then x = 1; else x = 2; end if x",
             "dim x as int if flag then x = 1; elif !flag then x = 2; else "
             "x = 3; end if x",
             "dim x as int if flag then 0 else x = 1; end if x",
             "dim x as int if flag then x = 1; else 0 end if x",
             "dim x as int if flag then 0 end if x = 1; x",
             "dim x as int x = 0; while flag x = x + 1; wend x",
             "dim x as int do x = 1; loop while flag x",
             "dim x as int do x = 1; loop until flag x",
             "dim x as int do x = 1; if flag then break end if loop while flag "
             "x",
             "dim x as int do do x = 1; loop while flag loop until flag x",
             "dim x as int use(x = 1); x",
             "dim x as int print(x = 1); x",
             "dim x as int print(1, (x = 1) > 0); x",
             "dim x as int print(x = 1, x > 0); x",
             "dim x as int x = input(); x",
             "dim x as int x = input() + 1; x",
             "dim x as int sink(x = 1, x); x",
             "dim i as int data(i) = (i = 1); i",
             "dim array as int() array = data; array(0) = 1; array(0)",
             "dim a as int() a = array(3); a(0)",
             "dim x as int dim a as int() a = array(x = 3); x",
             "dim x as int if flag and ((x = 1) > 0) then x else 0 end if",
             "dim x as int if flag or ((x = 1) > 0) then 0 else x end if",
             "dim x as int if !(flag and ((x = 1) > 0)) then 0 else x end if",
             "dim x as int dim b as bool if b = (flag and ((x = 1) > 0)) then "
             "x else 0 end if",
             "dim x as int if (flag and ((x = 1) > 0)) or ((x = 2) > 0) then x "
             "else x end if",
             "dim x as int if flag and ((x = 1) > 0) and (x > 0) then x else 0 "
             "end if",
             "dim x as int x = 1; if flag then dim x as int x = 2; use(x); end "
             "if x",
             "dim x as int if flag then 0 else 1 end if use(x);",
         }) {
        auto result = analyzeBody(body);
        require(
            result.errors.empty() && result.functions.size() == 1,
            "Rejected initialized reads: " + body +
                (result.errors.empty() ? ""
                                       : "\n" + result.errors.front().message));
    }
}

void checkUninitialized() {
    for (const auto& [body, variable] :
         std::vector<std::pair<std::string, std::string>>{
             {"dim x as int x", "x"},
             {"dim x as int print(x); 0", "x"},
             {"dim x as int print(x, (x = 1) > 0); 0", "x"},
             {"dim x as int print(1, x > 0); 0", "x"},
             {"dim x as int x = x + 1; x", "x"},
             {"dim x, y as int x = 1; y", "y"},
             {"dim x as int if flag then x = 1; end if x", "x"},
             {"dim x as int if flag then x = 1; elif !flag then x = 2; end "
              "if x",
              "x"},
             {"dim x as int while flag x = 1; wend x", "x"},
             {"dim x as int do use(x); x = 1; loop while flag x", "x"},
             {"dim x as int do if flag then break end if x = 1; loop until "
              "flag x",
              "x"},
             {"do dim x as int if flag then x = 1; end if use(x); x = 2; loop "
              "while flag 0",
              "x"},
             {"dim x as int x = 1; if flag then dim x as int use(x); end if x",
              "x"},
             {"dim x as int sink(x, x = 1); x", "x"},
             {"dim x as int use(x + (x = 1)); x", "x"},
             {"dim x as int flag and ((x = 1) > 0); x", "x"},
             {"dim x as int flag or ((x = 1) > 0); x", "x"},
             {"dim x as int if flag or ((x = 1) > 0) then x else 0 end if",
              "x"},
             {"dim x as int if flag and ((x = 1) > 0) then 0 else x end if",
              "x"},
             {"dim i as int data(i = 1) = i; 0", "i"},
             {"dim i as int data(i) = 1; 0", "i"},
             {"dim array as int() array(0) = 1; 0", "array"},
             {"dim array as int() array = array; 0", "array"},
         }) {
        auto result = analyzeBody(body);
        require(result.functions.empty() && !result.errors.empty(),
                "Accepted uninitialized read: " + body);
        const auto expected =
            "Variable '" + variable + "' may be read before initialization";
        bool found = false;
        for (const auto& error : result.errors)
            found = found || error.message == expected;
        require(found, "Incorrect initialization diagnostic: " + body);
    }

    auto array = analyzeBody("dim array as int() array(0) = 1; 0");
    require(array.errors.size() == 1,
            "Evaluating an address on two boolean paths must not duplicate the "
            "diagnostic");
    auto chain = analyzeBody("dim a, b, c as int a = b = c; 0");
    require(chain.errors.size() == 1 &&
                chain.errors[0].message.find("'c'") != std::string::npos,
            "An assignment chain must read its rightmost value before storing "
            "its targets");
}

void checkDiagnosticAndRecovery() {
    std::vector<fetor::SourceFile> files;
    files.push_back(parse("bad.fed",
                          "function bad(flag as bool) as int\n"
                          "    dim x as int\n"
                          "    if flag then x = 1; end if\n"
                          "    x\nend function\n"));
    files.push_back(
        parse("good.fed", "function good(x as int) as int x end function"));
    auto result = fetor::analyze(std::move(files));
    require(
        result.errors.size() == 1 && result.functions.size() == 1 &&
            result.functions[0].function->name == "good",
        "An uninitialized read must not prevent analysis of other functions");
    require(
        result.errors[0].sourceName == "bad.fed" &&
            result.errors[0].location.line == 4 &&
            result.errors[0].location.column == 4,
        "The diagnostic must identify the read, rather than the declaration");
}

std::unique_ptr<fetor::Op> variable(fetor::LocalId id) {
    return std::make_unique<fetor::Op>(fetor::SourceLocation{1, 0},
                                       fetor::Type{fetor::TypeKind::Int},
                                       fetor::LocalBinding{id, "value"});
}

void checkCfgBoundary() {
    // No AST and no convention about the numeric value of a parameter binding.
    fetor::FunctionCFG parameter;
    parameter.sourceName = "independent.fed";
    parameter.parameterIds = {37};
    parameter.blocks.push_back({fetor::Return{variable(37)}});
    std::vector<fetor::AnalysisError> errors;
    fetor::detail::checkInitialization(parameter, errors);
    require(errors.empty(),
            "Initialization must use explicit parameter IDs without reading "
            "the AST");
    parameter.parameterIds.clear();
    fetor::detail::checkInitialization(parameter, errors);
    require(errors.size() == 1,
            "An arbitrary local ID must not be mistaken for a parameter");

    fetor::FunctionCFG graph;
    graph.sourceName = "uncompacted.fed";
    const auto type = fetor::Type{fetor::TypeKind::Int};
    const auto location = fetor::SourceLocation{1, 0};
    auto assignment = std::make_unique<fetor::Op>(
        location, type,
        fetor::AssignOp{fetor::LocalBinding{91, "value"},
                        std::make_unique<fetor::Op>(location, type,
                                                    fetor::LiteralOp{"1"})});
    graph.blocks.push_back({fetor::Execute{std::move(assignment), 2}});
    // A dead predecessor must not remove a fact established on the live path.
    graph.blocks.push_back({fetor::Execute{
        fetor::LocalDeclaration{location, type, {{91, "value"}}}, 2}});
    graph.blocks.push_back({fetor::Return{variable(91)}});
    errors.clear();
    fetor::detail::checkInitialization(graph, errors);
    require(errors.empty(),
            "Initialization must ignore unreachable predecessors without "
            "requiring CFG compaction");
    graph.entry = 1;
    fetor::detail::checkInitialization(graph, errors);
    require(errors.size() == 1,
            "A reachable declaration must still clear initialization");
}

}  // namespace

int main() {
    try {
        checkInitialized();
        checkUninitialized();
        checkDiagnosticAndRecovery();
        checkCfgBoundary();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
