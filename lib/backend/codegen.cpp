#include "fetor/codegen.h"

#include <algorithm>
#include <charconv>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <unordered_map>
#include <utility>

#include "fetor/utils/overloaded.h"

namespace fetor {
namespace {

class Generator {
   public:
    Generator(const AnalysisResult& analysis, const FunctionCFG& main)
        : analysis_(analysis), graph_(&main), functions_{&main} {}

    vm::ProgramImage build() {
        const auto& function = *graph_->function;
        if (!function.parameters.empty() ||
            !function.returnType.isScalar(TypeKind::Int))
            fail(function.location,
                 "Code generation currently requires main() as int");
        begin({"start"});
        emit(vm::Initialize{}, function.location);
        emit(vm::Call{{"main_entry"}}, function.location);
        emit(vm::Halt{}, function.location);
        for (std::size_t i = 0; i < functions_.size(); ++i) {
            graph_ = functions_[i];
            buildFunction();
        }
        image_.data.push_back({"memory", vm::bankSize});
        return std::move(image_);
    }

   private:
    void buildFunction() {
        const auto& function = *graph_->function;
        requireScalar(function.returnType, function.location);
        locals_.clear();
        frameBytes_ = 0;
        nextLabel_ = 0;
        const auto count = function.parameters.size();
        if (count > (vm::bankSize - vm::frameHeaderSize) / 8)
            fail(function.location, "Function parameters exceed the Data bank");
        for (std::size_t i = 0; i < count; ++i) {
            requireScalar(function.parameters[i].type,
                          function.parameters[i].location);
            const auto offset = static_cast<std::int32_t>(vm::frameHeaderSize +
                                                          8 * (count - i));
            locals_.emplace(graph_->parameterIds.at(i), vm::FrameSlot{-offset});
        }
        // Allocate each local once, independently of block emission order.
        for (const auto& block : graph_->blocks)
            if (const auto* execution = std::get_if<Execute>(&block.terminator))
                if (const auto* declaration =
                        std::get_if<LocalDeclaration>(&execution->statement))
                    allocate(*declaration);
        begin({function.name + "_entry"});
        const auto entry = image_.code.size() - 1;
        emit(vm::Enter{0},
             function.location);  // Patched after temporaries are known.
        nextBlock_ = 0;
        jump(graph_->entry);
        for (BlockId id = 0; id < graph_->blocks.size(); ++id) {
            nextBlock_ = id + 1;
            begin(label(id));
            std::visit([&](const auto& node) { lower(node); },
                       graph_->blocks[id].terminator);
        }
        std::get<vm::Enter>(image_.code[entry].instructions[0]).bytes =
            frameBytes_;
    }

    const AnalysisResult& analysis_;
    const FunctionCFG* graph_;
    std::vector<const FunctionCFG*>
        functions_;  // Reachable definitions, also the worklist.
    vm::ProgramImage image_;
    std::unordered_map<vm::ConstantValue, vm::ConstantRef> constants_;
    std::unordered_map<LocalId, vm::FrameSlot> locals_;
    std::uint32_t codeBytes_ = 0;
    std::uint32_t constantBytes_ = 0;
    std::uint32_t frameBytes_ = 0;
    BlockId nextBlock_ = 0;
    std::size_t nextLabel_ = 0;

    vm::CodeLabel label(BlockId id) const {
        return {graph_->function->name + "_b" + std::to_string(id)};
    }
    vm::CodeLabel freshLabel() {
        return {graph_->function->name + "_logic" +
                std::to_string(nextLabel_++)};
    }
    void begin(const vm::CodeLabel& label) {
        image_.code.push_back({label.name, {}});
    }
    void jump(BlockId target) {
        if (target != nextBlock_)
            emit(vm::Jump{label(target)}, graph_->function->location);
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
    std::uint32_t reserve(std::uint32_t& used, std::size_t bytes,
                          SourceLocation location, const char* bank,
                          std::uint32_t capacity = vm::bankSize) {
        if (bytes > capacity - used)
            fail(location, std::string("Generated program exceeds the ") +
                               bank + " bank");
        const auto address = used;
        used += static_cast<std::uint32_t>(bytes);
        return address;
    }
    void emit(vm::Instruction instruction, SourceLocation location) {
        // The server cannot decode hlt in the bank's very last byte.
        reserve(codeBytes_, vm::instructionSize(instruction), location, "Code",
                vm::bankSize - 1);
        image_.code.back().instructions.push_back(std::move(instruction));
    }
    vm::FrameSlot temporary(SourceLocation location) {
        return {static_cast<std::int32_t>(
            reserve(frameBytes_, 8, location, "Data",
                    vm::bankSize - vm::frameHeaderSize))};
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
        const auto* text = std::get_if<std::string>(&value);
        reserve(constantBytes_, 8 + (text ? text->size() : 0), location,
                "Constants");
        vm::ConstantRef reference{"const_" +
                                  std::to_string(image_.constants.size())};
        image_.constants.push_back({reference.name, value});
        constants_.emplace(std::move(value), reference);
        return reference;
    }
    vm::Operand number(std::string_view spelling, SourceLocation location) {
        int base = 10;
        const auto prefix = spelling.substr(0, 2);
        if (prefix == "0x" || prefix == "0X") base = 16;
        if (prefix == "0b" || prefix == "0B") base = 2;
        if (base != 10) spelling.remove_prefix(2);
        std::uint64_t value = 0;
        const auto parsed = std::from_chars(
            spelling.data(), spelling.data() + spelling.size(), value, base);
        if (spelling.empty() || parsed.ec != std::errc{} ||
            parsed.ptr != spelling.data() + spelling.size())
            fail(location,
                 "Literal cannot be represented in a 64-bit VM value");
        return constant(value, location);
    }
    std::string unquote(std::string_view literal, SourceLocation location) {
        constexpr std::string_view escapes = "nrt0\\\"";
        constexpr std::string_view values{"\n\r\t\0\\\"", 6};
        std::string bytes;
        for (std::size_t i = 1; i + 1 < literal.size(); ++i) {
            auto character = literal[i];
            if (character == '\\') {
                const auto escape = escapes.find(literal[++i]);
                if (escape == std::string_view::npos)
                    fail(location, "Unsupported string escape");
                character = values[escape];
            }
            bytes.push_back(character);
        }
        return bytes;
    }
    vm::Operand literal(const LiteralOp& literal, const Op& operation) {
        const auto location = operation.location;
        if (operation.type.isScalar(TypeKind::Bool))
            return constant(literal.spelling == "true", location);
        if (operation.type.isScalar(TypeKind::String))
            return constant(unquote(literal.spelling, location), location);
        if (operation.type.isScalar(TypeKind::Char)) {
            // ANTLR's CHAR_LIT contains one Unicode code point, in UTF-8 here.
            const auto bytes = std::string_view(literal.spelling)
                                   .substr(1, literal.spelling.size() - 2);
            const auto lead = static_cast<unsigned char>(bytes.front());
            std::uint32_t codepoint = lead;
            if (bytes.size() > 1) {
                codepoint &= (1u << (7 - bytes.size())) - 1;
                for (std::size_t i = 1; i < bytes.size(); ++i)
                    codepoint = (codepoint << 6) |
                                (static_cast<unsigned char>(bytes[i]) & 0x3f);
            }
            return constant(codepoint, location);
        }
        return number(literal.spelling, location);
    }
    void allocate(const LocalDeclaration& declaration) {
        requireScalar(declaration.type, declaration.location);
        for (const auto& local : declaration.variables)
            locals_.emplace(local.id, temporary(declaration.location));
    }
    void lower(const LocalDeclaration&) {}
    void lower(const OpPtr& operation) { lower(*operation); }
    void lower(const PrintValue& print) {
        const auto& operation = *print.value;
        const auto& type = operation.type;
        auto format = vm::OutputFormat::Unsigned;
        if (type.isScalar(TypeKind::Int) || type.isScalar(TypeKind::Long))
            format = vm::OutputFormat::Signed;
        else if (type.isScalar(TypeKind::Bool))
            format = vm::OutputFormat::Boolean;
        else if (type.isScalar(TypeKind::Char))
            format = vm::OutputFormat::Character;
        else if (type.isScalar(TypeKind::String))
            format = vm::OutputFormat::Text;
        auto value = lower(operation);
        const auto* flag = print.newline
                               ? std::get_if<LiteralOp>(&print.newline->data)
                               : nullptr;
        std::optional<vm::Operand> newline;
        if (print.newline && !flag) newline = lower(*print.newline);
        emit(vm::Output{format, std::move(value)}, operation.location);
        if (flag && flag->spelling == "false") return;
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
    vm::Comparison comparison(BinaryOperator operation, const Type& type,
                              SourceLocation location) const {
        if (type.isScalar(TypeKind::String))
            return operation == BinaryOperator::Equal
                       ? vm::Comparison::TextEqual
                       : vm::Comparison::TextNotEqual;
        const bool signedValue =
            type.isScalar(TypeKind::Int) || type.isScalar(TypeKind::Long);
        using C = vm::Comparison;
        switch (operation) {
            case BinaryOperator::Equal:
                return C::Equal;
            case BinaryOperator::NotEqual:
                return C::NotEqual;
            case BinaryOperator::Less:
                return signedValue ? C::SignedLess : C::UnsignedLess;
            case BinaryOperator::LessEqual:
                return signedValue ? C::SignedLessEqual : C::UnsignedLessEqual;
            case BinaryOperator::Greater:
                return signedValue ? C::SignedGreater : C::UnsignedGreater;
            case BinaryOperator::GreaterEqual:
                return signedValue ? C::SignedGreaterEqual
                                   : C::UnsignedGreaterEqual;
            default:
                fail(location,
                     "Unsupported binary operator in this code generation "
                     "stage");
        }
    }
    vm::Arithmetic arithmetic(BinaryOperator operation,
                              const Type& type) const {
        const bool signedValue =
            type.isScalar(TypeKind::Int) || type.isScalar(TypeKind::Long);
        using A = vm::Arithmetic;
        switch (operation) {
            case BinaryOperator::Add:
                return A::Add;
            case BinaryOperator::Subtract:
                return A::Subtract;
            case BinaryOperator::Multiply:
                return A::Multiply;
            case BinaryOperator::Divide:
                return signedValue ? A::SignedDivide : A::UnsignedDivide;
            case BinaryOperator::FloorDivide:
                return signedValue ? A::SignedFloorDivide : A::UnsignedDivide;
            case BinaryOperator::Modulo:
                return signedValue ? A::SignedRemainder : A::UnsignedRemainder;
            case BinaryOperator::BitAnd:
                return A::BitAnd;
            case BinaryOperator::BitOr:
                return A::BitOr;
            case BinaryOperator::BitXor:
                return A::BitXor;
            case BinaryOperator::ShiftLeft:
                return A::ShiftLeft;
            case BinaryOperator::ShiftRight:
                return signedValue ? A::SignedShiftRight
                                   : A::UnsignedShiftRight;
            default:
                throw std::logic_error("Unexpected arithmetic operator");
        }
    }
    vm::Operand logical(const ChainOp& chain, SourceLocation location) {
        const auto result = temporary(location);
        const auto done = freshLabel();
        auto value = lower(*chain.first);
        emit(vm::Move64{result, std::move(value)}, location);
        chain.forEachTail([&](const Op& operand) {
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
        begin(done);
        return result;
    }
    vm::Operand lower(const Op& operation) {
        requireScalar(operation.type, operation.location);
        return std::visit(
            Overloaded{
                [&](const LiteralOp& literal) {
                    return this->literal(literal, operation);
                },
                [&](const InputOp&) -> vm::Operand {
                    using F = vm::InputFormat;
                    const auto& type = operation.type;
                    auto format = F::Unsigned;
                    if (type.isScalar(TypeKind::Int) ||
                        type.isScalar(TypeKind::Long))
                        format = F::Signed;
                    else if (type.isScalar(TypeKind::Byte))
                        format = F::Byte;
                    else if (type.isScalar(TypeKind::Bool))
                        format = F::Boolean;
                    else if (type.isScalar(TypeKind::Char))
                        format = F::Character;
                    else if (type.isScalar(TypeKind::String))
                        format = F::Text;
                    emit(vm::ReadLine{}, operation.location);
                    return compute<vm::ParseInput>(operation.location, format);
                },
                [&](const LocalBinding& local) -> vm::Operand {
                    // Freeze the read before evaluating operands with side
                    // effects.
                    return compute<vm::Move64>(operation.location,
                                               locals_.at(local.id));
                },
                [&](const AssignOp& assignment) -> vm::Operand {
                    auto value = lower(*assignment.value);
                    const auto* local =
                        std::get_if<LocalBinding>(&assignment.target);
                    if (!local)
                        fail(operation.location,
                             "Array assignment is not yet supported by code "
                             "generation");
                    emit(vm::Move64{locals_.at(local->id), value},
                         operation.location);
                    return value;
                },
                [&](const CallOp& call) -> vm::Operand {
                    const auto definition = std::find_if(
                        analysis_.functions.begin(), analysis_.functions.end(),
                        [&](const FunctionCFG& candidate) {
                            return candidate.function->name == call.function;
                        });
                    if (definition == analysis_.functions.end())
                        fail(operation.location, "Function '" + call.function +
                                                     "' has no definition");
                    if (std::find(functions_.begin(), functions_.end(),
                                  &*definition) == functions_.end())
                        functions_.push_back(&*definition);
                    for (const auto& argument : call.arguments) {
                        auto value = lower(*argument);
                        emit(vm::Push64{std::move(value)}, argument->location);
                    }
                    emit(vm::Call{{call.function + "_entry"}},
                         operation.location);
                    if (!call.arguments.empty())
                        emit(vm::Drop{static_cast<std::uint32_t>(
                                 8 * call.arguments.size())},
                             operation.location);
                    const auto result = temporary(operation.location);
                    emit(vm::GetRV64{result}, operation.location);
                    return result;
                },
                [&](const UnaryOp& unary) -> vm::Operand {
                    auto value = lower(*unary.operand);
                    if (unary.operation == UnaryOperator::Positive)
                        return value;
                    if (unary.operation == UnaryOperator::Not)
                        return compute<vm::Compare64>(
                            operation.location, vm::Comparison::Equal,
                            std::move(value), constant(0u, operation.location));
                    if (unary.operation == UnaryOperator::BitNot)
                        return compute<vm::BitNot64>(operation.location,
                                                     std::move(value));
                    if (unary.operation != UnaryOperator::Negative)
                        fail(operation.location,
                             "Unsupported unary operator in this code "
                             "generation stage");
                    return compute<vm::Negate64>(operation.location,
                                                 std::move(value));
                },
                [&](const ChainOp& chain) -> vm::Operand {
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
                                comparison(chain.operation, type,
                                           operation.location),
                                std::move(value), std::move(right));
                            type = Type{TypeKind::Bool};
                        } else {
                            value = compute<vm::Arithmetic64>(
                                operation.location,
                                arithmetic(chain.operation, type),
                                std::move(value), std::move(right));
                        }
                    });
                    return value;
                },
                [&](const auto&) -> vm::Operand {
                    fail(
                        operation.location,
                        "Unsupported expression in this code generation stage");
                },
            },
            operation.data);
    }
    void requireScalar(const Type& type, SourceLocation location) const {
        if (!type.isBuiltinScalar())
            fail(location, "This type is not yet supported by code generation");
    }
};

}  // namespace

GenerationResult generate(const AnalysisResult& analysis) {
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
        return Generator(analysis, *main).build();
    } catch (const AnalysisError& error) {
        return std::vector<AnalysisError>{error};
    }
}

}  // namespace fetor
