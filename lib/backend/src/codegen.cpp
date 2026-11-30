#include "fetor/codegen.h"

#include <algorithm>
#include <limits>
#include <optional>
#include <set>
#include <unordered_map>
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
                [](const PrintValue& print) -> std::optional<SourceLocation> {
                    return print.location.line ? print.location
                                               : print.value->location;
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
        : analysis_(analysis), graph_(&main), functions_{&main} {}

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
        program_.data.push_back({"memory", vm::bankSize});
        return std::move(program_);
    }

   private:
    void buildFunction() {
        const auto& function = *graph_->function;
        requireValue(function.returnType, function.location);
        vm::FunctionDebugInfo debug{function.name,
                                    function.returnType,
                                    entryLabel(function.name),
                                    {},
                                    {graph_->sourceName, function.location}};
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
        for (BlockId id = 0; id < graph_->blocks.size(); ++id) {
            begin(label(id));
            initialized_ = graph_->blocks[id].initialized;
            initialized_.insert(graph_->parameterIds.begin(),
                                graph_->parameterIds.end());
            const auto location = expressionLocation(graph_->blocks[id]);
            if (location) {
                currentExpression_ = debug.expressions.size();
                currentExpressionOrigin_ = *location;
                debug.expressions.push_back({{graph_->sourceName, *location},
                                             label(id),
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

    const AnalysisResult& analysis_;
    const FunctionCFG* graph_;
    std::vector<const FunctionCFG*>
        functions_;  // Reachable definitions, also the worklist.
    vm::Program program_;
    std::unordered_map<vm::ConstantValue, vm::ConstantRef> constants_;
    std::unordered_map<LocalId, vm::FrameSlot> locals_;
    std::uint32_t frameBytes_ = 0;
    std::size_t nextLabel_ = 0;
    std::optional<vm::ExpressionId> currentExpression_;
    SourceLocation currentExpressionOrigin_;
    std::set<LocalId> initialized_;

    static vm::CodeLabel entryLabel(const std::string& name) {
        return {name + "_entry"};
    }
    vm::CodeLabel label(BlockId id) const {
        return {graph_->function->name + "_b" + std::to_string(id)};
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
    void lower(const Exit&) {
        fail(graph_->function->location,
             "Unexpected function fallthrough in code generation");
    }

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
    void lower(const OpPtr& operation) { lower(*operation); }
    void lower(const PrintValue& print) {
        const auto& operation = *print.value;
        auto value = lower(operation);
        const auto flag = print.newline
                              ? backend::booleanLiteral(*print.newline)
                              : std::nullopt;
        std::optional<vm::Operand> newline;
        if (print.newline && !flag) newline = lower(*print.newline);
        output(operation.type, std::move(value), operation.location);
        if (flag && !*flag) return;
        std::optional<vm::CodeLabel> done;
        if (newline) {
            const auto append = freshLabel();
            done = freshLabel();
            emit(vm::JumpIfNonzero{*newline, append}, operation.location);
            emit(vm::Jump{*done}, operation.location);
            begin(append);
        }
        emit(vm::Output{vm::OutputFormat::Byte,
                        constant(10u, operation.location)},
             operation.location);
        if (done) begin(*done);
    }
    void output(const Type& type, vm::Operand value, SourceLocation location) {
        if (!type.isArray()) {
            emit(vm::Output{backend::outputFormat(type), std::move(value)},
                 location);
            return;
        }
        const auto present = freshLabel(), done = freshLabel();
        emit(vm::JumpIfNonzero{value, present}, location);
        emit(vm::Output{vm::OutputFormat::Text,
                        constant(std::string("null"), location)},
             location);
        emit(vm::Jump{done}, location);
        begin(present);
        std::vector<vm::FrameSlot> indices;
        outputDimensions(type.elementType(), value, type.outerRank(), indices,
                         location);
        begin(done);
    }
    void outputDimensions(const Type& element, const vm::Operand& array,
                          std::size_t rank, std::vector<vm::FrameSlot>& indices,
                          SourceLocation location) {
        const auto byte = [&](unsigned value) {
            emit(vm::Output{vm::OutputFormat::Byte, constant(value, location)},
                 location);
        };
        byte('[');
        const auto length = compute<vm::ArrayLength>(
            location, array, static_cast<std::uint32_t>(indices.size()));
        const auto index = temporary(location);
        emit(vm::Move64{index, constant(0u, location)}, location);
        const auto loop = freshLabel(), body = freshLabel(),
                   done = freshLabel();
        begin(loop);
        auto condition = compute<vm::Compare64>(
            location, vm::Comparison::UnsignedLess, index, length);
        emit(vm::JumpIfNonzero{condition, body}, location);
        emit(vm::Jump{done}, location);
        begin(body);
        const auto separator = freshLabel(), item = freshLabel();
        emit(vm::JumpIfNonzero{index, separator}, location);
        emit(vm::Jump{item}, location);
        begin(separator);
        byte(',');
        byte(' ');
        begin(item);
        indices.push_back(index);
        if (indices.size() < rank) {
            outputDimensions(element, array, rank, indices, location);
        } else {
            for (const auto& value : indices) emit(vm::Push64{value}, location);
            const auto address = temporary(location);
            emit(vm::ArrayAddress{address, array,
                                  static_cast<std::uint32_t>(rank)},
                 location);
            emit(vm::Drop{static_cast<std::uint32_t>(rank * vm::wordSize)},
                 location);
            const auto quote = element.isScalar(TypeKind::String) ? '"'
                               : element.isScalar(TypeKind::Char) ? '\''
                                                                  : 0;
            if (quote) byte(quote);
            output(element, vm::IndirectSlot{address}, location);
            if (quote) byte(quote);
        }
        indices.pop_back();
        emit(vm::Arithmetic64{index, vm::Arithmetic::Add, index,
                              constant(1u, location)},
             location);
        emit(vm::Jump{loop}, location);
        begin(done);
        byte(']');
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
    vm::Operand lower(const LiteralOp&, const Op& operation) {
        return constant(backend::literalValue(operation, graph_->sourceName),
                        operation.location);
    }
    vm::Operand lower(const InputOp&, const Op& operation) {
        emit(vm::ReadLine{}, operation.location);
        return compute<vm::ParseInput>(operation.location,
                                       backend::inputFormat(operation.type));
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
                       },
                       assignment.target);
        emit(vm::Move64{std::move(target), value}, operation.location);
        if (const auto* local = std::get_if<LocalBinding>(&assignment.target))
            initialized_.insert(local->id);
        return value;
    }
    vm::Operand lower(const CallOp& call, const Op& operation) {
        const auto definition =
            std::find_if(analysis_.functions.begin(), analysis_.functions.end(),
                         [&](const FunctionCFG& candidate) {
                             return candidate.function->name == call.function;
                         });
        if (definition == analysis_.functions.end())
            fail(operation.location,
                 "Function '" + call.function + "' has no definition");
        if (std::find(functions_.begin(), functions_.end(), &*definition) ==
            functions_.end())
            functions_.push_back(&*definition);
        for (const auto& argument : call.arguments) {
            auto value = lower(*argument);
            emit(vm::Push64{std::move(value)}, argument->location);
        }
        emit(vm::Call{entryLabel(call.function)}, operation.location);
        if (!call.arguments.empty())
            emit(vm::Drop{static_cast<std::uint32_t>(vm::wordSize *
                                                     call.arguments.size())},
                 operation.location);
        return compute<vm::GetRV64>(operation.location);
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
        auto element = type;
        while (element.isArray()) element = element.elementType();
        if (!element.isBuiltinScalar())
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
