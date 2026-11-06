#include <algorithm>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>

#include "fetor/codegen.h"
#include "fetor/parse.h"

namespace {
using namespace fetor::vm;

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

const FunctionDebugInfo& function(const Program& program,
                                  const std::string& name) {
    const auto found = std::find_if(
        program.debug.functions.begin(), program.debug.functions.end(),
        [&](const auto& info) { return info.name == name; });
    require(found != program.debug.functions.end(),
            "Missing function: " + name);
    return *found;
}

const VariableDebugInfo& local(const FunctionDebugInfo& info,
                               const std::string& type) {
    const auto found = std::find_if(
        info.locals.begin(), info.locals.end(),
        [&](const auto& variable) { return variable.type.toString() == type; });
    require(found != info.locals.end(), "Missing local of type " + type);
    return *found;
}

Program compile(bool optimized) {
    const std::pair<std::string, std::string> sources[] = {
        {"main.fed", R"(function main() as int
    dim matrix as long(,)
    dim text as string
    dim pending as int()(,)
    matrix = array(1, 2);
    text = "ok";
    helper(2, matrix, text);
    0
end function
)"},
        {"helper.fed",
         R"(function helper(value as int, matrix as long(,), text as string) as long(,)
    if value > 0 then
        dim value as long
        value = 7L;
        print(value);
    else
        dim value as bool
        value = false;
        print(value);
    end if
    print(value);
    print(matrix);
    print(text);
    if value > 1 then helper(value - 1, matrix, text); end if
    matrix
end function
function unused() as int 0 end function
)"},
    };
    std::vector<fetor::SourceFile> files;
    for (const auto& [name, source] : sources) {
        auto parsed = fetor::parse(source);
        require(parsed.tree && parsed.errors.empty(), "Cannot parse " + name);
        files.push_back({name, std::move(parsed.tree)});
    }
    auto analysis = fetor::analyze(std::move(files));
    require(analysis.errors.empty(), "Cannot analyze debug fixture");
    auto result = fetor::generate(analysis, optimized);
    require(std::holds_alternative<Program>(result),
            "Cannot generate debug fixture");
    auto program = std::get<Program>(std::move(result));
    for (const auto& graph : analysis.functions) {
        if (graph.function->name == "unused") continue;
        const auto& info = function(program, graph.function->name);
        for (std::size_t i = 0; i < graph.parameterIds.size(); ++i)
            require(info.parameters.at(i).id == graph.parameterIds[i],
                    "Parameter IDs must match explicit CFG bindings");
        for (const auto& block : graph.blocks) {
            const auto* execute =
                std::get_if<fetor::Execute>(&block.terminator);
            if (!execute) continue;
            const auto* declaration =
                std::get_if<fetor::LocalDeclaration>(&execute->statement);
            if (!declaration) continue;
            for (const auto& binding : declaration->variables) {
                const auto found =
                    std::find_if(info.locals.begin(), info.locals.end(),
                                 [&](const auto& variable) {
                                     return variable.id == binding.id;
                                 });
                require(found != info.locals.end() &&
                            found->name == binding.name &&
                            found->type == declaration->type,
                        "Local descriptions must retain their CFG bindings");
            }
        }
    }
    // All further checks run after the AST and CFG have been destroyed.
    return program;
}

bool accessAt(const Program& program, const VariableDebugInfo& variable,
              std::size_t line, bool store) {
    for (const auto& fragment : program.code)
        for (const auto& instruction : fragment.instructions) {
            if (instruction.origin.sourceName != variable.origin.sourceName ||
                instruction.origin.location.line != line)
                continue;
            const auto* move = std::get_if<Move64>(&instruction.data);
            if (!move) continue;
            const auto* slot = store ? std::get_if<FrameSlot>(&move->target)
                                     : std::get_if<FrameSlot>(&move->value);
            if (slot && slot->offset == variable.slot.offset) return true;
        }
    return false;
}

void checkDebugInfo(bool optimized) {
    const auto program = compile(optimized);
    require(program.debug.functions.size() == 2,
            "Only emitted functions need metadata; recursion must not "
            "duplicate it");
    const auto& main = function(program, "main");
    const auto& helper = function(program, "helper");
    require(main.returnType.isScalar(fetor::TypeKind::Int) &&
                main.parameters.empty() && main.locals.size() == 3 &&
                helper.returnType.toString() == "long(,)" &&
                helper.parameters.size() == 3 && helper.locals.size() == 2,
            "Function signatures and declared locals must survive generation");
    const std::string names[] = {"value", "matrix", "text"};
    const std::string types[] = {"int", "long(,)", "string"};
    const std::int32_t offsets[] = {-32, -24, -16};
    for (std::size_t i = 0; i < helper.parameters.size(); ++i) {
        const auto& parameter = helper.parameters[i];
        require(parameter.name == names[i] &&
                    parameter.type.toString() == types[i] &&
                    parameter.slot.offset == offsets[i] &&
                    parameter.origin.sourceName == "helper.fed" &&
                    parameter.origin.location.line == 1 &&
                    parameter.origin.location.column > 0 &&
                    accessAt(program, parameter, 11 + i, false),
                "Parameter order, types and locations must match the call ABI");
    }
    const auto& longValue = local(helper, "long");
    const auto& boolValue = local(helper, "bool");
    require(
        longValue.name == "value" && boolValue.name == "value" &&
            longValue.origin.location.line == 3 &&
            boolValue.origin.location.line == 7 &&
            accessAt(program, longValue, 4, true) &&
            accessAt(program, longValue, 5, false) &&
            accessAt(program, boolValue, 8, true) &&
            accessAt(program, boolValue, 9, false),
        "Shadowed locals must describe the slots actually read and written");
    require(
        accessAt(program, local(main, "long(,)"), 5, true) &&
            accessAt(program, local(main, "string"), 6, true) &&
            local(main, "int()(,)").type.arrayRanks ==
                std::vector<std::size_t>{1, 2},
        "Locals must retain array shapes, unused declarations and real slots");

    for (const auto& info : program.debug.functions) {
        require(info.origin.sourceName == info.name + ".fed" &&
                    info.origin.location.line == 1,
                "Function origins must identify their own source file");
        const auto entry =
            std::find_if(program.code.begin(), program.code.end(),
                         [&](const auto& fragment) {
                             return fragment.name == info.entry.name;
                         });
        require(entry != program.code.end() && !entry->instructions.empty(),
                "Function metadata must refer to an emitted entry label");
        const auto* enter = std::get_if<Enter>(&entry->instructions[0].data);
        require(enter && enter->bytes == info.frameBytes,
                "Frame size must include the final temporary allocation");
        std::set<std::size_t> ids;
        std::set<std::int32_t> slots;
        for (const auto& parameter : info.parameters) {
            require(ids.insert(parameter.id).second &&
                        slots.insert(parameter.slot.offset).second,
                    "Parameters need distinct identities and slots");
        }
        for (const auto& variable : info.locals) {
            require(
                ids.insert(variable.id).second &&
                    slots.insert(variable.slot.offset).second &&
                    variable.slot.offset >= 0 &&
                    variable.slot.offset % wordSize == 0 &&
                    variable.slot.offset + wordSize <= info.frameBytes &&
                    variable.origin.sourceName == info.origin.sourceName,
                "Locals need distinct identities and slots inside their frame");
        }
    }
}
}  // namespace

int main() {
    try {
        checkDebugInfo(false);
        checkDebugInfo(true);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
