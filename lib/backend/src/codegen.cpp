#include "fetor/codegen.h"

#include <algorithm>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "fetor/utils/overloaded.h"
#include "target.h"

namespace fetor {
namespace {

std::optional<SourceLocation> expressionLocation(const BasicBlock& block) {
    if (const auto* execution = std::get_if<Execute>(&block.terminator))
        return std::visit(
            Overloaded{
                [](const LocalDeclaration&) -> std::optional<SourceLocation> {
                    return std::nullopt;
                },
                [](const OpPtr& operation) -> std::optional<SourceLocation> {
                    return operation->location;
                },
            },
            execution->statement);
    if (const auto* branch = std::get_if<Branch>(&block.terminator))
        return branch->condition->location;
    if (const auto* result = std::get_if<Return>(&block.terminator))
        return result->value->location;
    return std::nullopt;
}

class Lowerer {
   public:
    Lowerer(const AnalysisResult& analysis, const FunctionCFG& main)
        : graph_(&main), functions_{&main}, scheduled_{&main} {
        for (const auto& function : analysis.functions)
            definitions_.emplace(function.function->name, &function);
        for (const auto& layout : analysis.classes)
            layouts_.emplace(layout.type, &layout);
        const auto addImport = [&](const Function& function,
                                   const std::string& source) {
            if (function.external)
                imports_.emplace(
                    function.name,
                    Import{*function.external, {source, function.location}});
        };
        for (const auto& file : analysis.files)
            if (file.tree)
                for (const auto& function : file.tree->functions)
                    addImport(*function, file.name);
        for (const auto& member : analysis.memberFunctions)
            addImport(*member.signature, member.source);
    }

    vm::Program build() {
        const auto& function = *graph_->function;
        if (!function.parameters.empty() ||
            !function.returnType.isScalar(TypeKind::Int))
            fail(function.location,
                 "Code generation currently requires main() as int");
        begin({"start"});
        emit(vm::Initialize{}, function.location);
        emit(vm::Call{entryLabel("main")}, function.location);
        emit(vm::Halt{}, function.location);
        for (std::size_t i = 0; i < functions_.size(); ++i) {
            graph_ = functions_[i];
            buildFunction();
        }
        program_.data.push_back(
            {"memory",
             vm::bankSize,
             {functions_.front()->sourceName, function.location}});
        for (const auto& fragment : program_.code)
            checkImportCollision(fragment.name);
        for (const auto& constant : program_.constants) {
            checkImportCollision(constant.name);
            if (std::holds_alternative<std::string>(constant.value))
                checkImportCollision(backend::stringDataLabel(constant.name));
        }
        for (const auto& data : program_.data) checkImportCollision(data.name);
        for (const auto& table : program_.methodTables)
            checkImportCollision(table.label);
        return std::move(program_);
    }

   private:
    void buildFunction() {
        const auto& function = *graph_->function;
        if (!function.isConstructor())
            requireValue(function.returnType, function.location);
        vm::FunctionDebugInfo debug{
            function.displayName.empty() ? function.name : function.displayName,
            function.returnType,
            entryLabel(function.name),
            {},
            {graph_->sourceName, function.location},
            0,
            {},
            {},
            {}};
        locals_.clear();
        frameBytes_ = 0;
        nextLabel_ = 0;
        initialized_ = {graph_->parameterIds.begin(),
                        graph_->parameterIds.end()};
        const auto count = function.parameters.size();
        if (count > (vm::bankSize - vm::frameHeaderSize) / vm::wordSize)
            fail(function.location, "Function parameters exceed the Data bank");
        for (std::size_t i = 0; i < count; ++i) {
            const auto& parameter = function.parameters[i];
            requireValue(parameter.type, parameter.location);
            const auto id = graph_->parameterIds.at(i);
            const auto slot = vm::parameterSlot(i, count);
            locals_.emplace(id, slot);
            debug.parameters.push_back(
                {id,
                 parameter.name,
                 parameter.type,
                 slot,
                 {graph_->sourceName, parameter.location}});
        }
        // Allocate each local once, independently of block emission order.
        for (const auto& block : graph_->blocks)
            if (const auto* execution = std::get_if<Execute>(&block.terminator))
                if (const auto* declaration =
                        std::get_if<LocalDeclaration>(&execution->statement))
                    allocate(*declaration, debug.locals);
        begin(entryLabel(function.name));
        const auto entry = program_.code.size() - 1;
        emit(vm::Enter{0},
             function.location);  // Patched after temporaries are known.
        jump(graph_->entry);
        for (std::size_t id = 0; id < graph_->blocks.size(); ++id) {
            begin(label(BlockId{id}));
            initialized_ = graph_->blocks[id].initialized;
            initialized_.insert(graph_->parameterIds.begin(),
                                graph_->parameterIds.end());
            const auto location = expressionLocation(graph_->blocks[id]);
            if (location) {
                currentExpression_ = ExpressionId{debug.expressions.size()};
                currentExpressionOrigin_ = *location;
                debug.expressions.push_back({{graph_->sourceName, *location},
                                             label(BlockId{id}),
                                             graph_->blocks[id].visible});
            }
            std::visit([&](const auto& node) { lower(node); },
                       graph_->blocks[id].terminator);
            currentExpression_.reset();
        }
        debug.lastFragment = program_.code.size() - 1;
        std::get<vm::Enter>(program_.code[entry].instructions[0].data).bytes =
            frameBytes_;
        debug.frameBytes = frameBytes_;
        program_.debug.functions.push_back(std::move(debug));
    }

    const FunctionCFG* graph_;
    std::vector<const FunctionCFG*>
        functions_;  // Reachable definitions, also the worklist.
    // Both indexes borrow elements of the immutable analysis.
    std::unordered_set<const FunctionCFG*> scheduled_;
    std::unordered_map<std::string, const FunctionCFG*> definitions_;
    std::map<Type, const ClassLayout*> layouts_;
    struct Import {
        ExternalFunction function;
        SourceOrigin origin;
    };
    std::unordered_map<std::string, Import> imports_;
    std::unordered_map<std::string, SourceOrigin> externalTargets_;

    void checkImportCollision(const std::string& name) const {
        const auto found = externalTargets_.find(name);
        if (found != externalTargets_.end())
            throw AnalysisError{found->second.sourceName,
                                found->second.location,
                                "External symbol '" + name +
                                    "' conflicts with a generated label"};
    }
    std::set<std::pair<std::string, std::string>> libraries_;
    vm::Program program_;
    std::map<Type, std::size_t> methodTables_;
    std::unordered_map<vm::ConstantValue, vm::ConstantRef> constants_;
    std::unordered_map<LocalId, vm::FrameSlot> locals_;
    std::uint32_t frameBytes_ = 0;
    std::size_t nextLabel_ = 0;
    std::optional<ExpressionId> currentExpression_;
    SourceLocation currentExpressionOrigin_;
    std::set<LocalId> initialized_;

    static vm::CodeLabel entryLabel(const std::string& name) {
        return {name + "_entry"};
    }
    vm::CodeLabel label(BlockId id) const {
        return {graph_->function->name + "_b" + std::to_string(index(id))};
    }
    vm::CodeLabel freshLabel() {
        return {graph_->function->name + "_logic" +
                std::to_string(nextLabel_++)};
    }
    void begin(const vm::CodeLabel& label) {
        program_.code.push_back({label.name, {}});
    }
    void jump(BlockId target) {
        emit(vm::Jump{label(target)}, currentExpression_
                                          ? currentExpressionOrigin_
                                          : graph_->function->location);
    }
    void lower(const Execute& execution) {
        std::visit([&](const auto& statement) { lower(statement); },
                   execution.statement);
        jump(execution.target);
    }
    void lower(const Jump& instruction) { jump(instruction.target); }
    void lower(const Branch& branch) {
        auto condition = lower(*branch.condition);
        emit(vm::JumpIfNonzero{std::move(condition), label(branch.trueTarget)},
             branch.condition->location);
        jump(branch.falseTarget);
    }
    void lower(const Return& result) {
        auto value = lower(*result.value);
        emit(vm::SetRV64{std::move(value)}, result.value->location);
        emit(vm::Return{}, result.value->location);
    }
    void lower(const Exit&) { emit(vm::Return{}, graph_->function->location); }

    [[noreturn]] void fail(SourceLocation location, std::string message) const {
        throw AnalysisError{graph_->sourceName, location, std::move(message)};
    }
    void emit(vm::InstructionData instruction, SourceLocation location) {
        program_.code.back().instructions.push_back(
            {std::move(instruction),
             {graph_->sourceName, location},
             currentExpression_,
             {initialized_.begin(), initialized_.end()}});
    }
    vm::FrameSlot temporary(SourceLocation location) {
        // Only representation limits belong here. Target capacity is checked
        // after the complete frame and instruction sequence are known.
        if (frameBytes_ >
            std::numeric_limits<std::int32_t>::max() - vm::wordSize)
            fail(location, "Function frame exceeds the addressable range");
        const vm::FrameSlot slot{static_cast<std::int32_t>(frameBytes_)};
        frameBytes_ += vm::wordSize;
        return slot;
    }
    template <typename Instruction, typename... Operands>
    vm::Operand compute(SourceLocation location, Operands... operands) {
        const auto target = temporary(location);
        emit(Instruction{target, std::move(operands)...}, location);
        return target;
    }
    vm::Operand constant(vm::ConstantValue value, SourceLocation location) {
        const auto existing = constants_.find(value);
        if (existing != constants_.end()) return existing->second;
        vm::ConstantRef reference{"const_" +
                                  std::to_string(program_.constants.size())};
        program_.constants.push_back(
            {reference.name, value, {graph_->sourceName, location}});
        constants_.emplace(std::move(value), reference);
        return reference;
    }
    void allocate(const LocalDeclaration& declaration,
                  std::vector<vm::VariableDebugInfo>& debug) {
        requireValue(declaration.type, declaration.location);
        for (const auto& local : declaration.variables) {
            const auto slot = temporary(declaration.location);
            locals_.emplace(local.id, slot);
            debug.push_back({local.id,
                             local.name,
                             declaration.type,
                             slot,
                             {graph_->sourceName, declaration.location}});
        }
    }
    void lower(const LocalDeclaration& declaration) {
        for (const auto& local : declaration.variables)
            initialized_.erase(local.id);
    }
    void lower(const OpPtr& operation) {
        if (operation->type.isVoid())
            invoke(std::get<CallOp>(operation->data), operation->location);
        else
            lower(*operation);
    }
    vm::Operand logical(const ChainOp& chain, SourceLocation location) {
        const auto result = temporary(location);
        const auto done = freshLabel();
        auto value = lower(*chain.first);
        emit(vm::Move64{result, std::move(value)}, location);
        std::vector<std::set<LocalId>> skipped;
        chain.forEachTail([&](const Op& operand) {
            skipped.push_back(initialized_);
            if (chain.operation == BinaryOperator::And) {
                const auto next = freshLabel();
                emit(vm::JumpIfNonzero{result, next}, location);
                emit(vm::Jump{done}, location);
                begin(next);
            } else {
                emit(vm::JumpIfNonzero{result, done}, location);
            }
            auto right = lower(operand);
            emit(vm::Move64{result, std::move(right)}, location);
        });
        for (const auto& path : skipped)
            for (auto id = initialized_.begin(); id != initialized_.end();)
                if (!path.count(*id))
                    id = initialized_.erase(id);
                else
                    ++id;
        begin(done);
        return result;
    }
    vm::Operand lower(const Op& operation) {
        requireValue(operation.type, operation.location);
        return std::visit(
            [&](const auto& node) { return lower(node, operation); },
            operation.data);
    }
    vm::Operand lower(const LiteralOp& literal, const Op& operation) {
        return constant(backend::literalValue(literal), operation.location);
    }
    vm::Operand normalize(vm::Operand value, const Type& type,
                          SourceLocation location) {
        if (!type.isIntegerScalar() || type.integerBits() == 64) return value;
        return compute<vm::ConvertInteger>(
            location, backend::integerFormat(type), std::move(value));
    }
    vm::Operand lower(const ConvertOp& conversion, const Op& operation) {
        auto value = lower(*conversion.value);
        const auto& from = conversion.value->type;
        if (from.integerBits() < operation.type.integerBits() &&
            !from.isSignedInteger())
            return value;
        return normalize(std::move(value), operation.type, operation.location);
    }
    vm::Operand lower(const ArrayOp& array, const Op& operation) {
        for (const auto& dimension : array.dimensions) {
            auto value = lower(*dimension);
            emit(vm::Push64{std::move(value)}, dimension->location);
        }
        auto result = compute<vm::AllocateArray>(
            operation.location,
            static_cast<std::uint32_t>(array.dimensions.size()));
        emit(vm::Drop{static_cast<std::uint32_t>(array.dimensions.size() *
                                                 vm::wordSize)},
             operation.location);
        return result;
    }
    vm::Operand lower(const LocalBinding& local, const Op& operation) {
        // Freeze the read before evaluating operands with side
        // effects.
        return compute<vm::Move64>(operation.location, locals_.at(local.id));
    }
    vm::Operand lower(const AssignOp& assignment, const Op& operation) {
        auto value = lower(*assignment.value);
        auto target =
            std::visit(Overloaded{
                           [&](const LocalBinding& local) -> vm::Destination {
                               return locals_.at(local.id);
                           },
                           [&](const IndexOp& index) -> vm::Destination {
                               return elementAddress(index, operation.location);
                           },
                           [&](const FieldOp& field) -> vm::Destination {
                               return fieldAddress(field, operation.location);
                           },
                       },
                       assignment.target);
        emit(vm::Move64{std::move(target), value}, operation.location);
        if (const auto* local = std::get_if<LocalBinding>(&assignment.target))
            initialized_.insert(local->id);
        return value;
    }
    vm::CodeLabel link(const std::string& name, SourceLocation location) {
        const auto definition = definitions_.find(name);
        auto target = entryLabel(name);
        if (definition != definitions_.end()) {
            if (scheduled_.insert(definition->second).second)
                functions_.push_back(definition->second);
        } else {
            const auto imported = imports_.find(name);
            if (imported == imports_.end())
                fail(location, "Function '" + name + "' has no definition");
            const auto& [function, origin] = imported->second;
            target.name = function.symbol;
            externalTargets_.emplace(target.name, origin);
            if (libraries_.emplace(function.library, origin.sourceName).second)
                program_.libraries.push_back({function.library, origin});
        }
        return target;
    }

    vm::FrameSlot objectSlot(vm::Operand value, SourceLocation location) {
        if (const auto* frame = std::get_if<vm::FrameSlot>(&value))
            return *frame;
        const auto slot = temporary(location);
        emit(vm::Move64{slot, std::move(value)}, location);
        return slot;
    }

    void checkArgumentCount(std::size_t count, SourceLocation location) const {
        if (count > (vm::bankSize - vm::frameHeaderSize) / vm::wordSize)
            fail(location, "Call arguments exceed the Data bank");
    }

    void pushArguments(const std::vector<OpPtr>& arguments) {
        for (const auto& argument : arguments)
            emit(vm::Push64{lower(*argument)}, argument->location);
    }

    void dropArguments(std::size_t count, SourceLocation location) {
        if (count)
            emit(vm::Drop{static_cast<std::uint32_t>(count * vm::wordSize)},
                 location);
    }

    void invoke(const CallOp& call, SourceLocation location) {
        const auto* method = std::get_if<CallOp::Virtual>(&call.dispatch);
        const auto* external =
            std::get_if<CallOp::GenericExternal>(&call.dispatch);
        const auto count = call.arguments.size() + (method || external);
        checkArgumentCount(count, location);
        std::optional<vm::FrameSlot> receiver;
        if (method) {
            receiver = objectSlot(lower(method->receiver()), location);
            emit(vm::Push64{*receiver}, location);
        }
        pushArguments(call.arguments);
        if (external) {
            requireValue(external->typeArgument, location);
            emit(
                vm::Push64{constant(
                    backend::typeDescriptor(external->typeArgument), location)},
                location);
        }
        if (method)
            emit(vm::VirtualCall{*receiver,
                                 static_cast<std::uint32_t>(method->slot())},
                 location);
        else
            emit(vm::Call{link(call.function, location)}, location);
        dropArguments(count, location);
    }

    vm::Operand lower(const CallOp& call, const Op& operation) {
        invoke(call, operation.location);
        return compute<vm::GetRV64>(operation.location);
    }

    const vm::MethodTable& methodTable(const Type& type,
                                       SourceLocation location) {
        const auto [entry, added] =
            methodTables_.try_emplace(type, program_.methodTables.size());
        if (added) {
            const auto layout = layouts_.find(type);
            if (layout == layouts_.end())
                fail(location, "Missing class layout for " + type.toString());
            vm::MethodTable table{"__class_" + std::to_string(entry->second),
                                  type,
                                  {graph_->sourceName, location},
                                  {},
                                  {}};
            for (const auto& field : layout->second->fields) {
                requireValue(field.type, location);
                table.fields.push_back({field.name, field.type});
            }
            for (const auto* method : layout->second->methods)
                table.methods.push_back(link(method->name, location));
            program_.methodTables.push_back(std::move(table));
        }
        return program_.methodTables.at(entry->second);
    }

    vm::Operand lower(const ObjectOp& object, const Op& operation) {
        const auto location = operation.location;
        const auto& table = methodTable(operation.type, location);
        if (table.fields.size() >
            (vm::bankSize - vm::objectHeaderSize) / vm::wordSize)
            fail(location, "Object exceeds the Data bank");
        const auto self = temporary(location);
        emit(vm::AllocateObject{self,
                                static_cast<std::uint32_t>(table.fields.size()),
                                table.label},
             location);
        const auto count = object.arguments.size() + 1;
        checkArgumentCount(count, location);
        emit(vm::Push64{self}, location);
        pushArguments(object.arguments);
        emit(vm::Call{link(object.constructor, location)}, location);
        dropArguments(count, location);
        return self;
    }

    vm::IndirectSlot fieldAddress(const FieldOp& field,
                                  SourceLocation location) {
        const auto object = objectSlot(lower(*field.object), location);
        const auto address = temporary(location);
        emit(vm::FieldAddress{address, object,
                              static_cast<std::uint32_t>(field.slot)},
             location);
        return {address};
    }

    vm::Operand lower(const FieldOp& field, const Op& operation) {
        return compute<vm::Move64>(operation.location,
                                   fieldAddress(field, operation.location));
    }
    vm::Operand lower(const UnaryOp& unary, const Op& operation) {
        auto value = lower(*unary.operand);
        if (unary.operation == UnaryOperator::Positive) return value;
        if (unary.operation == UnaryOperator::Not)
            return compute<vm::Compare64>(
                operation.location, vm::Comparison::Equal, std::move(value),
                constant(0u, operation.location));
        if (unary.operation == UnaryOperator::BitNot)
            return normalize(
                compute<vm::BitNot64>(operation.location, std::move(value)),
                operation.type, operation.location);
        if (unary.operation != UnaryOperator::Negative)
            fail(operation.location,
                 "Unsupported unary operator in this code "
                 "generation stage");
        return normalize(
            compute<vm::Negate64>(operation.location, std::move(value)),
            operation.type, operation.location);
    }
    vm::Operand lower(const ChainOp& chain, const Op& operation) {
        if (chain.operation == BinaryOperator::And ||
            chain.operation == BinaryOperator::Or)
            return logical(chain, operation.location);
        auto value = lower(*chain.first);
        auto type = chain.first->type;
        chain.forEachTail([&](const Op& operand) {
            auto right = lower(operand);
            if (isComparison(chain.operation)) {
                value = compute<vm::Compare64>(
                    operation.location,
                    backend::comparison(chain.operation, type),
                    std::move(value), std::move(right));
                type = Type{TypeKind::Bool};
            } else {
                if ((chain.operation == BinaryOperator::ShiftLeft ||
                     chain.operation == BinaryOperator::ShiftRight) &&
                    type.integerBits() == 32)
                    emit(vm::CheckShift32{right}, operation.location);
                value = compute<vm::Arithmetic64>(
                    operation.location,
                    backend::arithmetic(chain.operation, type),
                    std::move(value), std::move(right));
                value = normalize(std::move(value), type, operation.location);
            }
        });
        return value;
    }
    vm::IndirectSlot elementAddress(const IndexOp& index,
                                    SourceLocation location) {
        auto array = lower(*index.base);
        for (const auto& item : index.indices) {
            auto value = lower(*item);
            emit(vm::Push64{std::move(value)}, item->location);
        }
        const auto address = temporary(location);
        emit(vm::ArrayAddress{address, std::move(array),
                              static_cast<std::uint32_t>(index.indices.size())},
             location);
        emit(vm::Drop{static_cast<std::uint32_t>(index.indices.size() *
                                                 vm::wordSize)},
             location);
        return {address};
    }
    vm::Operand lower(const IndexOp& index, const Op& operation) {
        return compute<vm::Move64>(operation.location,
                                   elementAddress(index, operation.location));
    }
    void requireValue(const Type& type, SourceLocation location) const {
        for (const auto rank : type.arrayRanks())
            if (rank > vm::maxArrayRank)
                fail(location, "Array rank exceeds the VM limit of " +
                                   std::to_string(vm::maxArrayRank));
        for (const auto& argument : type.arguments())
            requireValue(argument, location);
        const auto element = type.baseType();
        if (!element.isBuiltinScalar() && !element.isObject())
            fail(location, "This type is not yet supported by code generation");
    }
};

// Capacity depends on the final IR, so check it after optimization.
void checkLimits(const vm::Program& program) {
    const auto reserve = [](std::uint64_t& used, std::size_t bytes,
                            std::uint32_t capacity, const char* bank,
                            const SourceOrigin& origin) {
        if (bytes > capacity - used)
            throw AnalysisError{
                origin.sourceName, origin.location,
                std::string("Generated program exceeds the ") + bank + " bank"};
        used += bytes;
    };
    std::uint64_t codeBytes = 0, constantBytes = 0, dataBytes = 0;
    for (const auto& fragment : program.code)
        for (const auto& instruction : fragment.instructions) {
            reserve(codeBytes, vm::instructionSize(instruction),
                    vm::codeCapacity, "Code", instruction.origin);
            if (const auto* enter = std::get_if<vm::Enter>(&instruction.data))
                if (enter->bytes > vm::bankSize - vm::frameHeaderSize)
                    throw AnalysisError{instruction.origin.sourceName,
                                        instruction.origin.location,
                                        "Function frame exceeds the Data bank"};
        }
    for (const auto& constant : program.constants)
        reserve(constantBytes, vm::constantSize(constant.value), vm::bankSize,
                "Constants", constant.origin);
    for (const auto& table : program.methodTables)
        reserve(constantBytes, (table.methods.size() + 1) * vm::addressSize,
                vm::bankSize, "Constants", table.origin);
    for (const auto& data : program.data)
        reserve(dataBytes, data.bytes, vm::bankSize, "Data", data.origin);
}

}  // namespace

GenerationResult generate(const AnalysisResult& analysis, bool optimizeIR) {
    if (!analysis.errors.empty()) return analysis.errors;
    const auto main =
        std::find_if(analysis.functions.begin(), analysis.functions.end(),
                     [](const FunctionCFG& graph) {
                         return graph.function->name == "main";
                     });
    if (main == analysis.functions.end()) {
        const auto source =
            analysis.files.empty() ? "<program>" : analysis.files.front().name;
        return std::vector<AnalysisError>{
            {source, {}, "Entry function 'main' is required"}};
    }
    try {
        auto program = Lowerer(analysis, *main).build();
        if (optimizeIR) vm::optimize(program);
        checkLimits(program);
        return program;
    } catch (const AnalysisError& error) {
        return std::vector<AnalysisError>{error};
    }
}

}  // namespace fetor
