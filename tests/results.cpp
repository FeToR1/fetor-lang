#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "fetor/cfg.h"
#include "fetor/dot.h"
#include "fetor/parse.h"

namespace {

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

fetor::ParseResult parse(const std::string& source) {
    auto result = fetor::parse(source);
    require(result.tree && result.errors.empty(), "Cannot parse: " + source);
    return result;
}

fetor::AnalysisResult analyze(const std::string& source) {
    auto parsed = parse(source);
    std::vector<fetor::SourceFile> files;
    files.push_back({"results.fed", std::move(parsed.tree)});
    auto externals = parse(
        "function work() as int function early() as int function final() as int "
        "function later() as int function left() as int function right() as int "
        "function unreachable() as int function inside() as int function after() as int "
        "function leave() as int function tick() as int function done() as int");
    files.push_back({"externals.fed", std::move(externals.tree)});
    auto result = fetor::analyze(std::move(files));
    require(result.errors.empty(), "Cannot analyze: " + source);
    return result;
}

template <typename T>
std::size_t count(const fetor::FunctionCFG& graph) {
    std::size_t result = 0;
    for (const auto& block : graph.blocks)
        if (std::holds_alternative<T>(block.terminator)) ++result;
    return result;
}

const fetor::Return& returned(const fetor::FunctionCFG& graph,
                              fetor::BlockId id) {
    require(id < graph.blocks.size(), "Invalid return target");
    const auto* result =
        std::get_if<fetor::Return>(&graph.blocks[id].terminator);
    require(result && result->value,
            "Expected a result with an operation tree");
    return *result;
}

void checkAst() {
    auto parsed = parse(
        "function f(flag as bool) as int\n"
        "    work();\n"
        "    if flag then\n"
        "        early()\n"
        "    end if\n"
        "    final()\n"
        "end function");
    const auto& statements = parsed.tree->functions.at(0)->body->statements;
    require(statements.size() == 3, "Incorrect function body");
    require(dynamic_cast<const fetor::Expression*>(statements[0].get()),
            "A call with ';' must remain an ordinary expression");
    const auto* guard = dynamic_cast<const fetor::If*>(statements[1].get());
    require(guard && !guard->elseBody, "A guard must not need else");
    const auto* early = dynamic_cast<const fetor::Result*>(
        guard->thenBody.statements.at(0).get());
    require(early && early->value && early->location.line == 4,
            "Missing guard result or source location");
    require(dynamic_cast<const fetor::Result*>(statements[2].get()),
            "Missing final result");

    std::ostringstream dot;
    fetor::writeDot(*parsed.tree, dot);
    require(dot.str().find("label=\"result\"") != std::string::npos &&
                dot.str().find("callOrIndexer") != std::string::npos,
            "AST DOT must include result nodes and their expressions");

    for (const std::string source : {
             "function f() as int 1 2 end function",
             "function f() as int value() work(); end function",
             "function f() as int 1 dim x as int end function",
             "function f() as int if true then 1 work(); end if 0 end function",
         }) {
        auto invalid = fetor::parse(source);
        require(!invalid.tree && !invalid.errors.empty(),
                "A result must finish its block: " + source);
    }
}

void checkGuard() {
    auto analysis = analyze(
        "function f(flag as bool) as int "
        "if flag then early() end if "
        "later(); final() end function");
    const auto& graph = analysis.functions.at(0);
    const auto& branch =
        std::get<fetor::Branch>(graph.blocks.at(graph.entry).terminator);
    require(returned(graph, branch.trueTarget).value->operands.at(0)->value ==
                "early",
            "A guard must return its own expression");
    const auto& continuation = std::get<fetor::Computation>(
        graph.blocks.at(branch.falseTarget).terminator);
    require(
        continuation.operation->operands.at(0)->value == "later" &&
            returned(graph, continuation.target).value->operands.at(0)->value ==
                "final",
        "A false guard must execute the continuation");
    require(count<fetor::Return>(graph) == 2 && count<fetor::Exit>(graph) == 0,
            "A complete guard must have two results and no valueless exit");
    for (const std::string callee : {"early", "later", "final"})
        require(analysis.callGraph.edges.count({"f", callee}) == 1,
                "Missing call from a computation or result: " + callee);
}

void checkBothBranches() {
    auto analysis = analyze(
        "function f(flag as bool) as int "
        "if flag then left() else right() end if "
        "unreachable(); 99 end function");
    const auto& graph = analysis.functions.at(0);
    const auto& branch =
        std::get<fetor::Branch>(graph.blocks.at(graph.entry).terminator);
    require(
        returned(graph, branch.trueTarget).value->operands.at(0)->value ==
                "left" &&
            returned(graph, branch.falseTarget).value->operands.at(0)->value ==
                "right",
        "Both branches must return directly");
    require(
        graph.blocks.size() == 3 && count<fetor::Return>(graph) == 2,
        "The continuation after two returning branches must be unreachable");
    require(analysis.callGraph.edges.count({"f", "unreachable"}) == 0,
            "Unreachable calls must not enter the CFG call graph");

    auto nested = analyze(
        "function f(a as bool, b as bool) as int "
        "if a then if b then 10 else 20 end if else work(); end if "
        "30 end function");
    const auto& nestedGraph = nested.functions.at(0);
    const auto& outer = std::get<fetor::Branch>(
        nestedGraph.blocks.at(nestedGraph.entry).terminator);
    const auto& inner = std::get<fetor::Branch>(
        nestedGraph.blocks.at(outer.trueTarget).terminator);
    require(returned(nestedGraph, inner.trueTarget).value->value == "10" &&
                returned(nestedGraph, inner.falseTarget).value->value == "20",
            "Nested results must finish the function");
    const auto& work = std::get<fetor::Computation>(
        nestedGraph.blocks.at(outer.falseTarget).terminator);
    require(returned(nestedGraph, work.target).value->value == "30",
            "A branch with only actions must reach the final result");
}

void checkLoops() {
    auto before = analyze(
        "function f(flag as bool) as int while flag inside() wend after() end "
        "function");
    const auto& graph = before.functions.at(0);
    const auto& branch =
        std::get<fetor::Branch>(graph.blocks.at(graph.entry).terminator);
    require(
        returned(graph, branch.trueTarget).value->operands.at(0)->value ==
                "inside" &&
            returned(graph, branch.falseTarget).value->operands.at(0)->value ==
                "after",
        "A while-body result must return, while a false condition falls "
        "through");

    for (const std::string kind : {"while", "until"}) {
        auto after =
            analyze("function f(flag as bool) as int do inside() loop " + kind +
                    " flag after() end function");
        const auto& doGraph = after.functions.at(0);
        require(
            doGraph.blocks.size() == 1 &&
                returned(doGraph, doGraph.entry).value->operands.at(0)->value ==
                    "inside",
            "A do-body result must bypass the condition and continuation");
        require(after.callGraph.edges.count({"f", "after"}) == 0,
                "A do-body result must make the following code unreachable");
    }

    auto breaks = analyze(
        "function f(a as bool, b as bool) as int "
        "while a while b if a then break else leave() end if wend "
        "tick(); break wend done() end function");
    require(count<fetor::Return>(breaks.functions.at(0)) == 2 &&
                breaks.callGraph.edges.count({"f", "tick"}) == 1 &&
                breaks.callGraph.edges.count({"f", "done"}) == 1 &&
                breaks.callGraph.edges.count({"f", "leave"}) == 1,
            "Nested breaks and function results must coexist");
}

void checkDiscardAndDot() {
    auto discarded = analyze("function f() as int work(); 42 end function");
    const auto& discardedGraph = discarded.functions.at(0);
    require(count<fetor::Return>(discardedGraph) == 1 &&
                count<fetor::Computation>(discardedGraph) == 1 &&
                count<fetor::Exit>(discardedGraph) == 0,
            "Discarding a value must continue to the final result");

    auto value = analyze("function f() as int 42 end function");
    const auto& valueGraph = value.functions.at(0);
    require(valueGraph.blocks.size() == 1 &&
                returned(valueGraph, valueGraph.entry).value->value == "42",
            "A final expression must become a terminal result");
    std::ostringstream dot;
    fetor::writeDot(valueGraph, dot);
    require(dot.str().find("literal: 42") != std::string::npos &&
                dot.str().find("-> exit [penwidth=2, label=\"result\"]") !=
                    std::string::npos,
            "CFG DOT must show the returned expression and function exit");
}

void checkFibonacci() {
    for (const std::string body : {
             "if n <= 1 then n end if fib(n - 1) + fib(n - 2)",
             "if n <= 1 then n else fib(n - 1) + fib(n - 2) end if",
         }) {
        auto analysis =
            analyze("function fib(n as int) as int " + body + " end function");
        const auto& graph = analysis.functions.at(0);
        require(graph.blocks.size() == 3 && count<fetor::Return>(graph) == 2 &&
                    count<fetor::Exit>(graph) == 0,
                "Both Fibonacci forms must produce two terminal results");
        require(analysis.callGraph.edges.count({"fib", "fib"}) == 1,
                "Recursive calls inside a result must enter the call graph");
        const auto& branch =
            std::get<fetor::Branch>(graph.blocks.at(graph.entry).terminator);
        require(returned(graph, branch.trueTarget).value->value == "n",
                "Incorrect Fibonacci base case");
        const auto& sum = *returned(graph, branch.falseTarget).value;
        require(sum.operatorKind == fetor::Operator::Add &&
                    sum.operands.size() == 2 &&
                    sum.operands[0]->kind == fetor::OpKind::Call &&
                    sum.operands[1]->kind == fetor::OpKind::Call,
                "The recursive result must keep both call expressions");
    }
}

}  // namespace

int main() {
    try {
        checkAst();
        checkGuard();
        checkBothBranches();
        checkLoops();
        checkDiscardAndDot();
        checkFibonacci();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
