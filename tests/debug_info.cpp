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

std::size_t fragmentIndex(const Program& program, const CodeLabel& label) {
    const auto found = std::find_if(
        program.code.begin(), program.code.end(),
        [&](const auto& fragment) { return fragment.name == label.name; });
    require(found != program.code.end(), "Missing code label: " + label.name);
    return static_cast<std::size_t>(found - program.code.begin());
}

void checkCodeMapping(const Program& program) {
    std::size_t previousEnd = 0;
    for (const auto& info : program.debug.functions) {
        const auto first = fragmentIndex(program, info.entry);
        const auto end = fragmentIndex(program, info.end);
        require(first > previousEnd && first < end &&
                    program.code[end].instructions.empty(),
                "Function ranges must be ordered, disjoint and end at a label");
        previousEnd = end;
        require(!program.code[first].instructions.front().expression,
                "Function prologues must not inherit a caller's expression");
        for (std::size_t id = 0; id < info.expressions.size(); ++id) {
            const auto& expression = info.expressions[id];
            const auto entry = fragmentIndex(program, expression.entry);
            require(first < entry && entry < end &&
                        expression.origin.sourceName == info.origin.sourceName,
                    "Expression entries must belong to their function");
            const auto& code = program.code[entry].instructions;
            require(code.empty() || code.front().expression == id,
                    "The expression entry must point to its first instruction");
        }
        for (auto fragment = first; fragment < end; ++fragment)
            for (const auto& instruction :
                 program.code[fragment].instructions) {
                if (!instruction.expression) continue;
                const auto id = *instruction.expression;
                require(id < info.expressions.size(),
                        "Instruction expression IDs must resolve in their "
                        "function");
                const auto begin =
                    fragmentIndex(program, info.expressions[id].entry);
                const auto finish =
                    id + 1 < info.expressions.size()
                        ? fragmentIndex(program, info.expressions[id + 1].entry)
                        : end;
                require(
                    begin <= fragment && fragment < finish &&
                        instruction.origin.sourceName == info.origin.sourceName,
                    "An instruction must lie within its expression's code");
            }
    }
    for (const auto& instruction : program.code.front().instructions)
        require(
            !instruction.expression,
            "Bootstrap instructions must not belong to a source expression");
    require(previousEnd + 1 == program.code.size(),
            "The final function's end must bound all emitted code");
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
    checkCodeMapping(program);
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

void checkExpressions(bool optimized) {
    auto parsed = fetor::parse(R"(function main() as int
    dim value as int
    value = 1; value = value + 2;
    print(
        value +
        probe(),
        value > 0);
    if value > 0 and probe() > 0 then
        print(value);
    end if
    while value < 5
        value = value + 1;
    wend
    value
end function
function probe() as int
    1
end function
)");
    require(parsed.tree && parsed.errors.empty(),
            "Cannot parse expression fixture");
    std::vector<fetor::SourceFile> files;
    files.push_back({"expressions.fed", std::move(parsed.tree)});
    auto analysis = fetor::analyze(std::move(files));
    require(analysis.errors.empty(), "Cannot analyze expression fixture");
    auto result = fetor::generate(analysis, optimized);
    require(std::holds_alternative<Program>(result),
            "Cannot generate expression fixture");
    const auto& program = std::get<Program>(result);
    checkCodeMapping(program);
    const auto& main = function(program, "main");
    require(main.expressions.size() == 8,
            "Statements, conditions and results need separate step groups");
    std::set<std::size_t> columns;
    for (const auto& expression : main.expressions)
        if (expression.origin.location.line == 3)
            columns.insert(expression.origin.location.column);
    require(columns.size() == 2,
            "Two expressions on one line must keep distinct source positions");

    bool multilineCall = false, conditionCall = false, loop = false,
         resultGroup = false;
    std::set<std::size_t> conditionFragments;
    for (auto fragment = fragmentIndex(program, main.entry);
         fragment < fragmentIndex(program, main.end); ++fragment)
        for (const auto& instruction : program.code[fragment].instructions) {
            if (!instruction.expression) continue;
            const auto& expression =
                main.expressions.at(*instruction.expression);
            const auto line = expression.origin.location.line;
            if (std::holds_alternative<Call>(instruction.data)) {
                multilineCall |=
                    instruction.origin.location.line == 6 && line == 4;
                conditionCall |=
                    instruction.origin.location.line == 8 && line == 8;
            }
            if (line == 8) conditionFragments.insert(fragment);
            if (std::holds_alternative<JumpIfNonzero>(instruction.data))
                loop |= line == 11;
            if (std::holds_alternative<Return>(instruction.data))
                resultGroup |= line == 14;
            if (const auto* jump = std::get_if<Jump>(&instruction.data);
                jump && jump->target.name.rfind("main_b", 0) == 0)
                require(
                    instruction.origin.location.line == line,
                    "Continuation jumps must use their expression's origin");
        }
    require(
        multilineCall && conditionCall && conditionFragments.size() > 1 &&
            loop && resultGroup,
        "Groups must span multiline operands and short-circuit code, retaining "
        "exact instruction origins and control-flow boundaries");
    const auto& probe = function(program, "probe");
    require(probe.expressions.size() == 1 &&
                probe.expressions[0].origin.location.line == 17,
            "Callees must have their own expression IDs");
}

void checkEmptyExpression() {
    auto parsed = fetor::parse("function main() as int\n1;\n2\nend function");
    require(parsed.tree && parsed.errors.empty(),
            "Cannot parse empty expression fixture");
    std::vector<fetor::SourceFile> files;
    files.push_back({"empty.fed", std::move(parsed.tree)});
    auto result = fetor::generate(fetor::analyze(std::move(files)));
    require(std::holds_alternative<Program>(result),
            "Cannot generate empty expression fixture");
    const auto& program = std::get<Program>(result);
    checkCodeMapping(program);
    const auto& main = function(program, "main");
    require(main.expressions.size() == 2 &&
                main.expressions[0].origin.location.line == 2 &&
                main.expressions[1].origin.location.line == 3 &&
                program.code[fragmentIndex(program, main.expressions[0].entry)]
                    .instructions.empty(),
            "Removing a fallthrough jump must keep expression IDs and labels "
            "stable");
    for (const auto& fragment : program.code)
        for (const auto& instruction : fragment.instructions)
            if (instruction.expression)
                require(*instruction.expression == 1,
                        "The next expression must keep its ID after cleanup");
}

void checkBindings() {
    const auto program = compile(false);
    const auto& helper = function(program, "helper");
    const auto& inner = local(helper, "long");
    const auto outer = helper.parameters[0].id;
    const auto contains = [](const auto& ids, auto id) {
        return std::find(ids.begin(), ids.end(), id) != ids.end();
    };
    bool inside = false, outside = false, beforeStore = false,
         afterStore = false;
    for (const auto& expression : helper.expressions) {
        if (expression.origin.location.line == 5)
            inside = contains(expression.visible, inner.id) &&
                     !contains(expression.visible, outer);
        if (expression.origin.location.line == 11)
            outside = contains(expression.visible, outer) &&
                      !contains(expression.visible, inner.id);
    }
    for (const auto& fragment : program.code)
        for (const auto& instruction : fragment.instructions) {
            if (instruction.origin.sourceName != "helper.fed") continue;
            if (const auto* move = std::get_if<Move64>(&instruction.data)) {
                const auto* target = std::get_if<FrameSlot>(&move->target);
                if (instruction.origin.location.line == 4 && target &&
                    target->offset == inner.slot.offset)
                    beforeStore = !contains(instruction.initialized, inner.id);
            }
            if (instruction.origin.location.line == 5)
                afterStore = contains(instruction.initialized, inner.id);
        }
    require(
        inside && outside && beforeStore && afterStore,
        "Debug bindings must respect lexical shadowing and completed stores");

    auto parsed = fetor::parse(
        "function main() as int\ndim x as int\nfalse and ((x = 3) > "
        "0);\n0\nend function");
    std::vector<fetor::SourceFile> files;
    files.push_back({"short.fed", std::move(parsed.tree)});
    auto result = fetor::generate(fetor::analyze(std::move(files)), false);
    require(std::holds_alternative<Program>(result),
            "Cannot compile short-circuit metadata fixture");
    const auto& image = std::get<Program>(result);
    const auto id = function(image, "main").locals[0].id;
    bool joined = false;
    for (const auto& fragment : image.code)
        for (const auto& instruction : fragment.instructions)
            if (instruction.origin.location.line == 3)
                if (const auto* jump = std::get_if<Jump>(&instruction.data);
                    jump && jump->target.name.rfind("main_b", 0) == 0) {
                    joined = true;
                    require(!contains(instruction.initialized, id),
                            "A skipped RHS must not initialize its variable at "
                            "the join");
                }
    require(joined, "Missing short-circuit join");
}
}  // namespace

int main() {
    try {
        checkDebugInfo(false);
        checkDebugInfo(true);
        checkExpressions(false);
        checkExpressions(true);
        checkEmptyExpression();
        checkBindings();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
