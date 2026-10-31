#include "fetor/codegen.h"

#include <charconv>
#include <string_view>
#include <unordered_map>
#include <utility>

#include "fetor/utils/overloaded.h"

namespace fetor {
namespace {

class Generator {
   public:
    explicit Generator(const FunctionCFG& graph) : graph_(graph) {}

    vm::ProgramImage build() {
        const auto& function = *graph_.function;
        if (function.name != "main")
            fail(function.location, "Entry function 'main' is required");
        if (!function.parameters.empty() ||
            !function.returnType.isScalar(TypeKind::Int))
            fail(function.location,
                 "Code generation currently requires main() as int");
        image_.code.push_back(
            {function.name + "_b" + std::to_string(graph_.entry), {}});
        emit(vm::SetFP{0}, function.location);
        auto id = graph_.entry;
        // A straight-line walk must finish within the number of CFG blocks.
        for (std::size_t remaining = graph_.blocks.size();; --remaining) {
            if (!remaining)
                fail(function.location,
                     "Loops are not yet supported by code generation");
            const auto& terminator = graph_.blocks.at(id).terminator;
            if (const auto* execution = std::get_if<Execute>(&terminator)) {
                std::visit([&](const auto& statement) { lower(statement); },
                           execution->statement);
                id = execution->target;
            } else if (const auto* result = std::get_if<Return>(&terminator)) {
                auto value = lower(*result->value);
                emit(vm::SetRV64{std::move(value)}, result->value->location);
                break;
            } else {
                fail(function.location,
                     "Code generation currently supports only straight-line "
                     "statements and a result");
            }
        }
        emit(vm::Halt{}, function.location);
        if (frameBytes_) image_.data.push_back({"frame", frameBytes_});
        return std::move(image_);
    }

   private:
    const FunctionCFG& graph_;
    vm::ProgramImage image_;
    std::unordered_map<vm::ConstantValue, vm::ConstantRef> constants_;
    std::unordered_map<LocalId, vm::FrameSlot> locals_;
    std::uint32_t codeBytes_ = 0;
    std::uint32_t constantBytes_ = 0;
    std::uint32_t frameBytes_ = 0;

    [[noreturn]] void fail(SourceLocation location, std::string message) const {
        throw AnalysisError{graph_.sourceName, location, std::move(message)};
    }
    std::uint32_t reserve(std::uint32_t& used, std::size_t bytes,
                          SourceLocation location, const char* bank) {
        if (bytes > vm::bankSize - used)
            fail(location, std::string("Generated program exceeds the ") +
                               bank + " bank");
        const auto address = used;
        used += static_cast<std::uint32_t>(bytes);
        return address;
    }
    void emit(vm::Instruction instruction, SourceLocation location) {
        reserve(codeBytes_, vm::instructionSize(instruction), location, "Code");
        image_.code.back().instructions.push_back(std::move(instruction));
    }
    vm::FrameSlot temporary(SourceLocation location) {
        return {static_cast<std::int32_t>(
            reserve(frameBytes_, 8, location, "Data"))};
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
        vm::ConstantRef reference{"constant_" +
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
    void lower(const LocalDeclaration& declaration) {
        requireScalar(declaration.type, declaration.location);
        for (const auto& local : declaration.variables)
            locals_.emplace(local.id, temporary(declaration.location));
    }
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
        emit(vm::Output{format, std::move(value)}, operation.location);
        emit(vm::Output{vm::OutputFormat::Byte,
                        constant(10u, operation.location)},
             operation.location);
    }
    vm::Operand lower(const Op& operation) {
        requireScalar(operation.type, operation.location);
        return std::visit(
            Overloaded{
                [&](const LiteralOp& literal) {
                    return this->literal(literal, operation);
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
                [&](const UnaryOp& unary) -> vm::Operand {
                    auto value = lower(*unary.operand);
                    if (unary.operation == UnaryOperator::Positive)
                        return value;
                    if (unary.operation != UnaryOperator::Negative)
                        fail(operation.location,
                             "Unsupported unary operator in this code "
                             "generation stage");
                    return compute<vm::Negate64>(operation.location,
                                                 std::move(value));
                },
                [&](const ChainOp& chain) -> vm::Operand {
                    if (chain.operation != BinaryOperator::Add)
                        fail(
                            operation.location,
                            "Code generation currently supports only addition");
                    auto value = lower(*chain.first);
                    chain.forEachTail([&](const Op& operand) {
                        value = compute<vm::Add64>(operation.location,
                                                   std::move(value),
                                                   lower(operand));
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
    if (analysis.functions.size() != 1) {
        const auto source =
            analysis.files.empty() ? "<program>" : analysis.files.front().name;
        return std::vector<AnalysisError>{
            {source,
             {},
             "Code generation currently requires exactly one function "
             "definition: main"}};
    }
    try {
        return Generator(analysis.functions.front()).build();
    } catch (const AnalysisError& error) {
        return std::vector<AnalysisError>{error};
    }
}

}  // namespace fetor
