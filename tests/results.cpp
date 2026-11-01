#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "fetor/cfg.h"
#include "fetor/dot.h"
#include "fetor/parse.h"

namespace {

static_assert(
    !std::is_constructible_v<fetor::AssignOp::Target, fetor::LiteralOp>);
static_assert(!std::is_constructible_v<fetor::AssignOp::Target, fetor::CallOp>);
static_assert(
    !std::is_convertible_v<fetor::BinaryOperator, fetor::UnaryOperator>);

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
        "function work() as int function early() as int function final() as "
        "int "
        "function later() as int function left() as int function right() as "
        "int "
        "function unreachable() as int function inside() as int function "
        "after() as int "
        "function leave() as int function tick() as int function done() as "
        "int");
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

void checkElif() {
    const std::string source =
        "function f(x as int) as int\n"
        "if x < 0 then\n -1\n"
        "elif x == 0 then\n 0\n"
        "elif x < 10 then\n 1\n"
        "else\n 2\nend if\nend function";
    auto parsed = parse(source);
    const auto* branch = dynamic_cast<const fetor::If*>(
        parsed.tree->functions[0]->body->statements[0].get());
    for (std::size_t line : {2u, 4u, 6u}) {
        require(branch && branch->location.line == line && branch->elseBody,
                "Each elif must retain its source location and continuation");
        require(branch->thenBody.statements.size() == 1 &&
                    dynamic_cast<const fetor::Result*>(
                        branch->thenBody.statements[0].get()),
                "Every branch must keep its own function result");
        const auto* next = branch->elseBody->statements.at(0).get();
        if (line == 6)
            require(dynamic_cast<const fetor::Result*>(next),
                    "The final else must remain the fallback block");
        branch = dynamic_cast<const fetor::If*>(next);
    }
    auto analysis = analyze(source);
    const auto& graph = analysis.functions.at(0);
    require(count<fetor::Branch>(graph) == 3 &&
                count<fetor::Return>(graph) == 4 &&
                count<fetor::Exit>(graph) == 0,
            "An elif chain must branch in order and return on every path");
    for (const std::string body : {
             "if true then 1 elif false 2 end if",
             "if true then 1 else 2 elif false then 3 end if",
         }) {
        auto invalid =
            fetor::parse("function f() as int " + body + " end function");
        require(!invalid.tree && !invalid.errors.empty(),
                "Rejected malformed elif ordering or missing then");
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
    require(
        std::get<fetor::CallOp>(returned(graph, branch.trueTarget).value->data)
                .function == "early",
        "A guard must return its own expression");
    const auto& continuation = std::get<fetor::Execute>(
        graph.blocks.at(branch.falseTarget).terminator);
    require(std::get<fetor::CallOp>(
                std::get<fetor::OpPtr>(continuation.statement)->data)
                        .function == "later" &&
                std::get<fetor::CallOp>(
                    returned(graph, continuation.target).value->data)
                        .function == "final",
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
        std::get<fetor::CallOp>(returned(graph, branch.trueTarget).value->data)
                    .function == "left" &&
            std::get<fetor::CallOp>(
                returned(graph, branch.falseTarget).value->data)
                    .function == "right",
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
    require(std::get<fetor::LiteralOp>(
                returned(nestedGraph, inner.trueTarget).value->data)
                        .spelling == "10" &&
                std::get<fetor::LiteralOp>(
                    returned(nestedGraph, inner.falseTarget).value->data)
                        .spelling == "20",
            "Nested results must finish the function");
    const auto& work = std::get<fetor::Execute>(
        nestedGraph.blocks.at(outer.falseTarget).terminator);
    require(std::get<fetor::LiteralOp>(
                returned(nestedGraph, work.target).value->data)
                    .spelling == "30",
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
        std::get<fetor::CallOp>(returned(graph, branch.trueTarget).value->data)
                    .function == "inside" &&
            std::get<fetor::CallOp>(
                returned(graph, branch.falseTarget).value->data)
                    .function == "after",
        "A while-body result must return, while a false condition falls "
        "through");

    for (const std::string kind : {"while", "until"}) {
        auto after =
            analyze("function f(flag as bool) as int do inside() loop " + kind +
                    " flag after() end function");
        const auto& doGraph = after.functions.at(0);
        require(doGraph.blocks.size() == 1 &&
                    std::get<fetor::CallOp>(
                        returned(doGraph, doGraph.entry).value->data)
                            .function == "inside",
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
                count<fetor::Execute>(discardedGraph) == 1 &&
                count<fetor::Exit>(discardedGraph) == 0,
            "Discarding a value must continue to the final result");

    auto value = analyze("function f() as int 42 end function");
    const auto& valueGraph = value.functions.at(0);
    require(valueGraph.blocks.size() == 1 &&
                std::get<fetor::LiteralOp>(
                    returned(valueGraph, valueGraph.entry).value->data)
                        .spelling == "42",
            "A final expression must become a terminal result");
    std::ostringstream dot;
    fetor::writeDot(valueGraph, dot);
    require(dot.str().find("literal: 42") != std::string::npos &&
                dot.str().find("-> exit [penwidth=2, label=\"return\"]") !=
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
        require(std::get<fetor::LocalBinding>(
                    returned(graph, branch.trueTarget).value->data)
                        .name == "n",
                "Incorrect Fibonacci base case");
        const auto& sum = *returned(graph, branch.falseTarget).value;
        const auto& chain = std::get<fetor::ChainOp>(sum.data);
        require(chain.operation == fetor::BinaryOperator::Add &&
                    chain.rest.empty() &&
                    std::holds_alternative<fetor::CallOp>(chain.first->data) &&
                    std::holds_alternative<fetor::CallOp>(chain.second->data),
                "The recursive result must keep both call expressions");
    }
}

void checkChain() {
    auto analysis = analyze(
        "function f(a as int, b as int, c as int) as int a + b + c end "
        "function");
    const auto& graph = analysis.functions.at(0);
    const auto& chain =
        std::get<fetor::ChainOp>(returned(graph, graph.entry).value->data);
    require(
        chain.operation == fetor::BinaryOperator::Add && chain.rest.size() == 1,
        "An operation chain must keep all operands");
    std::vector<fetor::LocalId> ids;
    fetor::forEachOperand(
        *returned(graph, graph.entry).value, [&](const fetor::Op& operand) {
            ids.push_back(std::get<fetor::LocalBinding>(operand.data).id);
        });
    require(ids == graph.parameterIds,
            "Operand traversal must preserve source order");

    auto grouped = analyze(
        "function f(a as int, b as int, c as int) as int a + (b + c) end "
        "function");
    const auto& groupedGraph = grouped.functions.at(0);
    const auto& outer = std::get<fetor::ChainOp>(
        returned(groupedGraph, groupedGraph.entry).value->data);
    require(outer.rest.empty() &&
                std::holds_alternative<fetor::ChainOp>(outer.second->data),
            "Parenthesized right operands must keep their grouping");
}

void checkAssignmentTree() {
    for (const std::string expression : {"a = b = c", "a = (b = c)"}) {
        auto parsed = parse("function f(a as int, b as int, c as int) as int " +
                            expression + " end function");
        const auto* output = dynamic_cast<const fetor::Result*>(
            parsed.tree->functions.at(0)->body->statements.at(0).get());
        require(output && std::holds_alternative<fetor::AssignExpr>(
                              output->value->data),
                "Missing assignment result");
        const auto& outer = std::get<fetor::AssignExpr>(output->value->data);
        require(
            std::get<fetor::NameExpr>(outer.target->data).name == "a" &&
                std::holds_alternative<fetor::AssignExpr>(outer.value->data),
            "Assignment must associate to the right");
        const auto& inner = std::get<fetor::AssignExpr>(outer.value->data);
        require(std::get<fetor::NameExpr>(inner.target->data).name == "b" &&
                    std::get<fetor::NameExpr>(inner.value->data).name == "c",
                "The right assignment must retain its own operands");

        auto analysis =
            analyze("function f(a as int, b as int, c as int) as int " +
                    expression + " end function");
        const auto& graph = analysis.functions.at(0);
        const auto& operation = *returned(graph, graph.entry).value;
        const auto& outerAssignment = std::get<fetor::AssignOp>(operation.data);
        const auto& innerAssignment =
            std::get<fetor::AssignOp>(outerAssignment.value->data);
        require(
            graph.parameterIds.size() == 3 &&
                std::get<fetor::LocalBinding>(outerAssignment.target).id ==
                    graph.parameterIds[0] &&
                std::get<fetor::LocalBinding>(innerAssignment.target).id ==
                    graph.parameterIds[1] &&
                std::get<fetor::LocalBinding>(innerAssignment.value->data).id ==
                    graph.parameterIds[2],
            "The operation tree must keep assignment order and variable "
            "bindings");
    }

    auto grouped = parse(
        "function f(a as int, b as int, c as int) as int (a = b) = c end "
        "function");
    const auto& output = dynamic_cast<const fetor::Result&>(
        *grouped.tree->functions.at(0)->body->statements.at(0));
    require(std::holds_alternative<fetor::AssignExpr>(
                std::get<fetor::AssignExpr>(output.value->data).target->data),
            "Parentheses on the left must not be flattened into an assignment "
            "chain");
}

void checkLineBoundaries() {
    for (const std::string kind : {"while", "until"}) {
        for (const std::string ending : {"\n", "\r\n"}) {
            for (const std::string value : {"-1", "+1", "(-1)"}) {
                const std::string original =
                    "\n# comment with an unmatched )\n"
                    "function f(flag as bool) as int\n\n"
                    "    do\n"
                    "        '(';\n"
                    "        \"(\";\n"
                    "    loop " +
                    kind +
                    " flag # comment with an unmatched (\n\n"
                    "    " +
                    value +
                    "\n"
                    "end function\n# trailing comment )\n";
                std::string source;
                for (const auto ch : original)
                    source += ch == '\n' ? ending : std::string(1, ch);
                auto parsed = parse(source);
                const auto& body = *parsed.tree->functions.at(0)->body;
                require(body.statements.size() == 2,
                        "A loop condition must stop at a newline");
                const auto* loop =
                    dynamic_cast<const fetor::Loop*>(body.statements[0].get());
                const auto* output = dynamic_cast<const fetor::Result*>(
                    body.statements[1].get());
                require(
                    loop &&
                        std::get<fetor::NameExpr>(loop->condition->data).name ==
                            "flag",
                    "The following expression must not enter the loop "
                    "condition");
                require(
                    output &&
                        output->location.line >
                            loop->condition->location.line &&
                        std::get<fetor::UnaryExpr>(output->value->data)
                                .operation ==
                            (value == "+1" ? fetor::UnaryOperator::Positive
                                           : fetor::UnaryOperator::Negative),
                    "The following line must retain its unary result "
                    "expression");
                auto analysis = analyze(source);
                require(count<fetor::Return>(analysis.functions.at(0)) == 1 &&
                            count<fetor::Exit>(analysis.functions.at(0)) == 0,
                        "A result after a loop must produce a complete CFG");
            }
        }
    }

    for (const std::string source : {
             "function f(\n x as int,\n y as int\n) as int\n"
             " (\n x + # comment with (\n (y * 2)\n )\nend function\n",
             "function f(data as int(\n,\n)) as int\n data(\n 0,\n 1\n )\nend "
             "function\n",
             "function get() as int()\n\nfunction f() as int\n get(\n)(\n 0\n "
             ")\nend function\n",
             "function f(flag as bool) as int\n while flag\n (work());\n "
             "wend\n -1\nend function\n",
             "function f(flag as bool) as int\n while (\n flag and\n true\n "
             ")\n (work());\n wend\n -1\nend function\n",
             "function f(flag as bool) as int\n while flag\n -1\n wend\n "
             "0\nend function\n",
         }) {
        auto analysis = analyze(source);
        require(analysis.functions.size() == 1,
                "Multiline parentheses must preserve the function body");
    }

    for (const std::string source : {
             "function f() as int\n 1 +\n 2\nend function\n",
             "function f() as int\n 1\n +2\nend function\n",
             "function f() as int\n work()\n ;\nend function\n",
             "function f(data as int()) as int\n data\n (0)\nend function\n",
             "function f() as int\n (\n 1\nend function\n",
             "function f() as int\n 1)\nend function\n",
         }) {
        const auto parsed = fetor::parse(source);
        require(!parsed.tree && !parsed.errors.empty(),
                "A newline must not silently continue an unparenthesized "
                "expression");
    }
    // A failed parse with unmatched parentheses must not affect another lexer
    // instance.
    auto recovered = analyze(
        "function f(flag as bool) as int\n do\n 0;\n loop while flag\n -1\nend "
        "function\n");
    require(recovered.errors.empty(),
            "Parenthesis state must be local to each parse");
}

}  // namespace

int main() {
    try {
        checkAst();
        checkElif();
        checkGuard();
        checkBothBranches();
        checkLoops();
        checkDiscardAndDot();
        checkFibonacci();
        checkChain();
        checkAssignmentTree();
        checkLineBoundaries();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
