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
        if (graph_.blocks.size() != 1 ||
            !std::holds_alternative<Return>(
                graph_.blocks.at(graph_.entry).terminator))
            fail(function.location,
                 "Code generation currently supports a single result "
                 "expression");

        image_.code.push_back(
            {function.name + "_b" + std::to_string(graph_.entry), {}});
        emit(vm::SetFP{0}, function.location);
        const auto& result =
            std::get<Return>(graph_.blocks[graph_.entry].terminator);
        auto value = lower(*result.value);
        emit(vm::SetRV64{std::move(value)}, result.value->location);
        emit(vm::Halt{}, function.location);
        if (frameBytes_) image_.data.push_back({"frame", frameBytes_});
        return std::move(image_);
    }

   private:
    const FunctionCFG& graph_;
    vm::ProgramImage image_;
    std::unordered_map<std::uint64_t, vm::ConstantRef> constants_;
    std::uint32_t codeBytes_ = 0;
    std::uint32_t frameBytes_ = 0;

    [[noreturn]] void fail(SourceLocation location, std::string message) const {
        throw AnalysisError{graph_.sourceName, location, std::move(message)};
    }
    void emit(vm::Instruction instruction, SourceLocation location) {
        const auto bytes = vm::instructionSize(instruction);
        if (bytes > vm::bankSize - codeBytes_)
            fail(location, "Generated code exceeds the Code bank");
        codeBytes_ += bytes;
        image_.code.back().instructions.push_back(std::move(instruction));
    }
    vm::FrameSlot temporary(SourceLocation location) {
        if (frameBytes_ > vm::bankSize - 8)
            fail(location, "Generated frame exceeds the Data bank");
        const vm::FrameSlot slot{static_cast<std::int32_t>(frameBytes_)};
        frameBytes_ += 8;
        return slot;
    }
    vm::Operand constant(std::string_view spelling, SourceLocation location) {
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
        const auto existing = constants_.find(value);
        if (existing != constants_.end()) return existing->second;
        if (image_.constants.size() >= vm::bankSize / 8)
            fail(location, "Generated constants exceed the Constants bank");
        vm::ConstantRef reference{"constant_" +
                                  std::to_string(image_.constants.size())};
        image_.constants.push_back({reference.name, value});
        constants_.emplace(value, reference);
        return reference;
    }
    vm::Operand lower(const Op& operation) {
        if (!operation.type.isScalar(TypeKind::Int))
            fail(operation.location,
                 "Code generation currently supports only int expressions");
        return std::visit(
            Overloaded{
                [&](const LiteralOp& literal) {
                    return constant(literal.spelling, operation.location);
                },
                [&](const ChainOp& chain) -> vm::Operand {
                    if (chain.operation != BinaryOperator::Add)
                        fail(
                            operation.location,
                            "Code generation currently supports only addition");
                    auto value = lower(*chain.first);
                    chain.forEachTail([&](const Op& operand) {
                        auto right = lower(operand);
                        const auto target = temporary(operation.location);
                        emit(vm::Add64{target, std::move(value),
                                       std::move(right)},
                             operation.location);
                        value = target;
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
