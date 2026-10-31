#include <iostream>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "fetor/cfg.h"
#include "fetor/parse.h"

namespace {

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

fetor::AnalysisResult analyze(const std::string& source) {
    auto parsed = fetor::parse(source);
    require(parsed.tree && parsed.errors.empty(), "Cannot parse: " + source);
    std::vector<fetor::SourceFile> files;
    files.push_back({"scopes.fed", std::move(parsed.tree)});
    return fetor::analyze(std::move(files));
}

void checkVisibility() {
    for (const std::string source : {
             "function f(flag as bool) as int dim x as int x = 1; if flag then "
             "x = 2; end if x end function",
             "function f(flag as bool) as int if flag then dim x as int x = 1; "
             "x else dim x as int x = 2; x end if end function",
             "function f(flag as bool) as int while flag dim x as int x = 1; "
             "break wend while flag dim x as string x = \"new\"; break wend 0 "
             "end function",
             "function f(flag as bool) as int do dim flag as int flag = 1; "
             "loop until flag 0 end function",
             "function takeInt(x as int) as int function takeString(x as "
             "string) as int function f(flag as bool) as int dim x as int x = "
             "1; if flag then takeInt(x); dim x as string x = \"inner\"; "
             "takeString(x); end if x end function",
             "function target(x as int) as int function f() as int target(0); "
             "dim target as int target = 1; target end function",
             "function takeInt(x as int) as int function takeString(x as "
             "string) as int "
             "function f(flag as bool) as int dim x as int x = 1; "
             "if flag then dim x as string x = \"middle\"; "
             "if flag then dim x as bool x = true; else dim x as char x = 'a'; "
             "end if "
             "takeString(x); end if takeInt(x); x end function",
         }) {
        auto result = analyze(source);
        require(result.errors.empty(), "Rejected valid scopes: " + source);
    }

    for (const std::string body : {
             "x = 1; dim x as int x",
             "if flag then dim x as int x = 1; end if x",
             "if flag then dim x as int x = 1; else x = 2; end if 0",
             "while flag dim x as int x = 1; break wend x",
             "while flag dim x as int x = 1; break wend if flag then x = 2; "
             "end if 0",
             "if flag then dim x as int if flag then dim y as int y = 1; end "
             "if x = y; end if 0",
             "while ready dim ready as bool ready = true; wend 0",
             "do dim ready as bool ready = true; loop until ready 0",
         }) {
        auto result = analyze("function f(flag as bool) as int " + body +
                              " end function");
        require(result.functions.empty() && !result.errors.empty(),
                "Accepted escaped local: " + body);
        require(result.errors[0].message.find("Unknown variable") !=
                    std::string::npos,
                "An invisible name must produce an unknown-variable error");
    }

    auto duplicate = analyze(
        "function f() as int dim x as int dim x as string 0 end function");
    require(duplicate.functions.empty() && duplicate.errors.size() == 1 &&
                duplicate.errors[0].message == "Duplicate local name 'x'",
            "Redeclarations in the same block must remain errors");
    auto parameter =
        analyze("function f(x as int) as int dim x as int x end function");
    require(parameter.functions.empty() && parameter.errors.size() == 1,
            "Parameters and the function body must share a scope");
    auto isolated = analyze(
        "function first() as int dim x as int x = 1; x end function function "
        "second() as int x end function");
    require(isolated.functions.size() == 1 && isolated.errors.size() == 1,
            "Local names must not escape into another function");
}

void checkShadowBindings() {
    for (const std::string declaration :
         {"int x = 2;", "string x = \"inner\";"}) {
        auto result = analyze(
            "function f(x as int, flag as bool) as int if flag then dim x as " +
            declaration + " end if x end function");
        require(result.errors.empty() && result.functions.size() == 1,
                "Cannot analyze parameter shadowing");
        const auto& graph = result.functions[0];
        const fetor::LocalBinding* declared = nullptr;
        const fetor::LocalBinding* assigned = nullptr;
        const fetor::Op* returned = nullptr;
        const fetor::Op* condition = nullptr;
        for (const auto& block : graph.blocks) {
            if (const auto* statement =
                    std::get_if<fetor::Execute>(&block.terminator)) {
                if (const auto* declaration =
                        std::get_if<fetor::LocalDeclaration>(
                            &statement->statement))
                    declared = &declaration->variables.at(0);
                if (const auto* operation =
                        std::get_if<fetor::OpPtr>(&statement->statement))
                    if (const auto* assignment =
                            std::get_if<fetor::AssignOp>(&(*operation)->data))
                        assigned = std::get_if<fetor::LocalBinding>(
                            &assignment->target);
            }
            if (const auto* output =
                    std::get_if<fetor::Return>(&block.terminator))
                returned = output->value.get();
            if (const auto* branch =
                    std::get_if<fetor::Branch>(&block.terminator))
                condition = branch->condition.get();
        }
        require(declared && assigned && returned && condition,
                "Incomplete shadowing CFG");
        require(assigned->id == declared->id &&
                    declared->id !=
                        std::get<fetor::LocalBinding>(returned->data).id,
                "A shadowing declaration and its uses need a distinct local "
                "identity");
        require(graph.parameterIds.size() == 2 &&
                    std::get<fetor::LocalBinding>(returned->data).id ==
                        graph.parameterIds[0] &&
                    std::get<fetor::LocalBinding>(condition->data).id ==
                        graph.parameterIds[1],
                "Outer parameter identities must survive nested scope removal");
        require(returned->type.isScalar(fetor::TypeKind::Int),
                "The final result must use the outer type");
    }
}

void checkSiblingBindings() {
    auto result = analyze(
        "function f(flag as bool) as int if flag then dim x, y as int x = 1; y "
        "= x; y else dim x, y as int x = 2; y = x; y end if end function");
    require(result.errors.empty() && result.functions.size() == 1,
            "Cannot analyze sibling scopes");
    std::set<fetor::LocalId> declaredIds;
    std::set<fetor::LocalId> returnedIds;
    for (const auto& block : result.functions[0].blocks) {
        if (const auto* statement =
                std::get_if<fetor::Execute>(&block.terminator)) {
            if (const auto* declaration =
                    std::get_if<fetor::LocalDeclaration>(&statement->statement))
                for (const auto& local : declaration->variables)
                    declaredIds.insert(local.id);
        }
        if (const auto* output =
                std::get_if<fetor::Return>(&block.terminator)) {
            returnedIds.insert(
                std::get<fetor::LocalBinding>(output->value->data).id);
        }
    }
    require(declaredIds.size() == 4 && returnedIds.size() == 2,
            "Sibling declarations must keep distinct identities even with "
            "matching names and types");
    for (const auto id : returnedIds)
        require(declaredIds.count(id) == 1,
                "Each result must refer to its own declaration");
}

void checkFunctionShadowing() {
    auto result = analyze(
        "function target(x as int) as int "
        "function f(flag as bool, data as int()) as int "
        "target(0); "
        "if flag then dim target as int() target = data; target(0) = 1; end if "
        "target(0) end function");
    require(result.errors.empty() && result.functions.size() == 1,
            "Function resolution must be restored after local shadowing");
    require(result.callGraph.edges.count({"f", "target"}) == 1,
            "Array indexing must not hide the surrounding function calls");
    std::size_t calls = 0;
    std::size_t indexes = 0;
    for (const auto& block : result.functions[0].blocks) {
        if (const auto* statement =
                std::get_if<fetor::Execute>(&block.terminator)) {
            if (const auto* operation =
                    std::get_if<fetor::OpPtr>(&statement->statement)) {
                if (std::holds_alternative<fetor::CallOp>((*operation)->data))
                    ++calls;
                if (const auto* assignment =
                        std::get_if<fetor::AssignOp>(&(*operation)->data))
                    if (std::holds_alternative<fetor::IndexOp>(
                            assignment->target))
                        ++indexes;
            }
        }
        if (const auto* output = std::get_if<fetor::Return>(&block.terminator))
            if (std::holds_alternative<fetor::CallOp>(output->value->data))
                ++calls;
    }
    require(calls == 2 && indexes == 1,
            "Calls and indexing must follow lexical bindings");
    auto scalar = analyze(
        "function target(x as int) as int function f() as int dim target as "
        "int target(0) end function");
    require(scalar.functions.empty() && !scalar.errors.empty() &&
                scalar.errors[0].message == "Cannot index a value of type int",
            "A visible scalar must shadow a global function");
}

}  // namespace

int main() {
    try {
        checkVisibility();
        checkShadowBindings();
        checkSiblingBindings();
        checkFunctionShadowing();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
