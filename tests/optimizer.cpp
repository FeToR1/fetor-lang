#include <cstdint>
#include <iostream>
#include <limits>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>

#include "fetor/codegen.h"
#include "fetor/parse.h"

namespace {
using namespace fetor::vm;

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

fetor::AnalysisResult analyze(const std::string& body,
                              const std::string& helpers = "") {
    auto parsed = fetor::parse("function main() as int\n" + body +
                               "\nend function\n" + helpers);
    require(parsed.tree && parsed.errors.empty(),
            "Cannot parse optimizer fixture: " + body);
    std::vector<fetor::SourceFile> files;
    files.push_back({"optimizer.fed", std::move(parsed.tree)});
    auto result = fetor::analyze(std::move(files));
    if (!result.errors.empty())
        throw std::runtime_error(result.errors.front().message);
    return result;
}

Program compile(const fetor::AnalysisResult& analysis, bool optimized) {
    auto result = fetor::generate(analysis, optimized);
    if (const auto* errors =
            std::get_if<std::vector<fetor::AnalysisError>>(&result))
        throw std::runtime_error(errors->front().message);
    return std::get<Program>(std::move(result));
}

std::size_t bytes(const Program& program) {
    std::size_t result = 0;
    for (const auto& fragment : program.code)
        for (const auto& instruction : fragment.instructions)
            result += instructionSize(instruction);
    return result;
}

template <typename T>
std::size_t count(const Program& program) {
    std::size_t result = 0;
    for (const auto& fragment : program.code)
        for (const auto& instruction : fragment.instructions)
            result += std::holds_alternative<T>(instruction.data);
    return result;
}

struct Trap {};
struct Outcome {
    ConstantValue result{std::uint64_t{0}};
    std::vector<ConstantValue> output;
    std::size_t inputs = 0;
    bool trapped = false;
};

// Small IR executor for differential tests. It models calls and frame
// addresses independently of optimizer facts and graph traversal.
class Machine {
   public:
    Outcome run(const Program& program, std::vector<std::string> input) {
        input_ = std::move(input);
        for (const auto& constant : program.constants)
            constants_[constant.name] = constant.value;
        for (const auto& fragment : program.code) {
            labels_[fragment.name] = code_.size();
            for (const auto& instruction : fragment.instructions)
                code_.push_back(instruction.data);
        }
        try {
            for (std::size_t fuel = 0; !halted_ && pc_ < code_.size(); ++fuel) {
                require(fuel < 100000, "Optimized program did not terminate");
                const auto current = pc_++;
                std::visit([&](const auto& node) { execute(node); },
                           code_[current]);
            }
        } catch (const Trap&) {
            outcome_.trapped = true;
        }
        outcome_.result = rv_;
        return outcome_;
    }

   private:
    struct CallFrame {
        std::int64_t fp;
        std::size_t pc;
    };
    struct Array {
        std::vector<std::uint64_t> dimensions;
        std::int64_t data;
    };
    std::vector<InstructionData> code_;
    std::map<std::string, std::size_t> labels_;
    std::map<std::string, ConstantValue> constants_;
    std::map<std::int64_t, ConstantValue> memory_;
    std::map<std::uint64_t, Array> arrays_;
    std::vector<CallFrame> calls_;
    std::vector<std::string> input_;
    Outcome outcome_;
    ConstantValue rv_{std::uint64_t{0}};
    std::string line_;
    std::int64_t fp_ = 0, sp_ = 0;
    std::int64_t hp_ = bankSize;
    std::size_t pc_ = 0;
    bool halted_ = false;

    void bounds(std::int64_t address) const {
        if (address < 0 || address + wordSize > bankSize) throw Trap{};
    }
    std::int64_t address(FrameSlot slot) const { return fp_ + slot.offset; }
    std::int64_t address(IndirectSlot slot) {
        return static_cast<std::int64_t>(word(read(slot.address)));
    }
    ConstantValue read(FrameSlot slot) {
        const auto at = address(slot);
        bounds(at);
        const auto found = memory_.find(at);
        return found == memory_.end() ? ConstantValue{std::uint64_t{0}}
                                      : found->second;
    }
    ConstantValue read(IndirectSlot slot) {
        const auto at = address(slot);
        bounds(at);
        const auto found = memory_.find(at);
        return found == memory_.end() ? ConstantValue{std::uint64_t{0}}
                                      : found->second;
    }
    ConstantValue read(const ConstantRef& ref) {
        return constants_.at(ref.name);
    }
    template <typename... T>
    ConstantValue read(const std::variant<T...>& operand) {
        return std::visit([&](const auto& value) { return read(value); },
                          operand);
    }
    template <typename Slot>
    void write(Slot slot, ConstantValue value) {
        const auto at = address(slot);
        bounds(at);
        memory_[at] = std::move(value);
    }
    template <typename... T>
    void write(const std::variant<T...>& slot, ConstantValue value) {
        std::visit([&](const auto& target) { write(target, value); }, slot);
    }
    std::uint64_t word(const ConstantValue& value) const {
        return std::get<std::uint64_t>(value);
    }
    void execute(const Initialize&) { fp_ = sp_ = 0; }
    void execute(const SetFP& node) { fp_ = node.address; }
    void execute(const Enter& node) {
        sp_ += node.bytes;
        if (sp_ > hp_) throw Trap{};
    }
    void execute(const Halt&) { halted_ = true; }
    void execute(const Move64& node) { write(node.target, read(node.value)); }
    void execute(const Negate64& node) {
        write(node.target, 0 - word(read(node.value)));
    }
    void execute(const BitNot64& node) {
        write(node.target, ~word(read(node.value)));
    }
    void execute(const GetRV64& node) { write(node.target, rv_); }
    void execute(const SetRV64& node) { rv_ = read(node.value); }
    void execute(const Output& node) {
        outcome_.output.push_back(read(node.value));
    }
    void execute(const Jump& node) { pc_ = labels_.at(node.target.name); }
    void execute(const JumpIfNonzero& node) {
        if (word(read(node.condition))) pc_ = labels_.at(node.target.name);
    }
    void execute(const Push64& node) {
        bounds(sp_);
        memory_[sp_] = read(node.value);
        sp_ += wordSize;
        if (sp_ > hp_) throw Trap{};
    }
    void execute(const Drop& node) {
        sp_ -= node.bytes;
        if (sp_ < 0) throw Trap{};
    }
    void execute(const Call& node) {
        calls_.push_back({fp_, pc_});
        sp_ += frameHeaderSize;
        if (sp_ > hp_) throw Trap{};
        fp_ = sp_;
        pc_ = labels_.at(node.target.name);
    }
    void execute(const Return&) {
        require(!calls_.empty(), "Return without a call");
        sp_ = fp_ - frameHeaderSize;
        fp_ = calls_.back().fp;
        pc_ = calls_.back().pc;
        calls_.pop_back();
    }
    void execute(const ConvertInteger& node) {
        const auto value = word(read(node.value));
        if (node.format == IntegerFormat::Byte)
            write(node.target, std::uint64_t{static_cast<std::uint8_t>(value)});
        else if (node.format == IntegerFormat::Unsigned32)
            write(node.target,
                  std::uint64_t{static_cast<std::uint32_t>(value)});
        else
            write(node.target,
                  static_cast<std::uint64_t>(static_cast<std::int64_t>(
                      static_cast<std::int32_t>(value))));
    }
    void execute(const CheckShift32& node) {
        if (word(read(node.count)) >= 32) throw Trap{};
    }
    void execute(const ReadLine&) {
        if (outcome_.inputs >= input_.size()) throw Trap{};
        line_ = input_[outcome_.inputs++];
    }
    void execute(const ParseInput& node) {
        if (node.format == InputFormat::Text) {
            write(node.target, line_);
            return;
        }
        try {
            const auto value = std::stoll(line_);
            if (node.format == InputFormat::Signed32 &&
                (value < std::numeric_limits<std::int32_t>::min() ||
                 value > std::numeric_limits<std::int32_t>::max()))
                throw Trap{};
            write(node.target, static_cast<std::uint64_t>(value));
        } catch (const std::invalid_argument&) {
            throw Trap{};
        } catch (const std::out_of_range&) {
            throw Trap{};
        }
    }
    void execute(const Arithmetic64& node) {
        const auto a = word(read(node.left)), b = word(read(node.right));
        const auto sa = static_cast<std::int64_t>(a),
                   sb = static_cast<std::int64_t>(b);
        std::uint64_t result = 0;
        switch (node.operation) {
            case Arithmetic::Add:
                result = a + b;
                break;
            case Arithmetic::Subtract:
                result = a - b;
                break;
            case Arithmetic::Multiply:
                result = a * b;
                break;
            case Arithmetic::BitAnd:
                result = a & b;
                break;
            case Arithmetic::BitOr:
                result = a | b;
                break;
            case Arithmetic::BitXor:
                result = a ^ b;
                break;
            case Arithmetic::UnsignedDivide:
                if (!b) throw Trap{};
                result = a / b;
                break;
            case Arithmetic::UnsignedRemainder:
                if (!b) throw Trap{};
                result = a % b;
                break;
            case Arithmetic::SignedDivide:
            case Arithmetic::SignedFloorDivide:
            case Arithmetic::SignedRemainder:
                if (!b) throw Trap{};
                if (sa == std::numeric_limits<std::int64_t>::min() && sb == -1)
                    result =
                        node.operation == Arithmetic::SignedRemainder ? 0 : a;
                else if (node.operation == Arithmetic::SignedRemainder)
                    result = sa % sb;
                else {
                    auto quotient = sa / sb;
                    if (node.operation == Arithmetic::SignedFloorDivide &&
                        sa % sb && (sa < 0) != (sb < 0))
                        --quotient;
                    result = quotient;
                }
                break;
            case Arithmetic::ShiftLeft:
                if (b >= 64) throw Trap{};
                result = a << b;
                break;
            case Arithmetic::UnsignedShiftRight:
                if (b >= 64) throw Trap{};
                result = a >> b;
                break;
            case Arithmetic::SignedShiftRight:
                if (b >= 64) throw Trap{};
                result = sa >> b;
                break;
        }
        write(node.target, result);
    }
    void execute(const Compare64& node) {
        const auto left = read(node.left), right = read(node.right);
        if (node.comparison == Comparison::TextEqual ||
            node.comparison == Comparison::TextNotEqual) {
            const bool equal =
                std::get<std::string>(left) == std::get<std::string>(right);
            write(node.target,
                  std::uint64_t{node.comparison == Comparison::TextEqual
                                    ? equal
                                    : !equal});
            return;
        }
        const auto a = word(left), b = word(right);
        const auto sa = static_cast<std::int64_t>(a),
                   sb = static_cast<std::int64_t>(b);
        bool result = false;
        switch (node.comparison) {
            case Comparison::Equal:
                result = a == b;
                break;
            case Comparison::NotEqual:
                result = a != b;
                break;
            case Comparison::SignedLess:
                result = sa < sb;
                break;
            case Comparison::SignedLessEqual:
                result = sa <= sb;
                break;
            case Comparison::SignedGreater:
                result = sa > sb;
                break;
            case Comparison::SignedGreaterEqual:
                result = sa >= sb;
                break;
            case Comparison::UnsignedLess:
                result = a < b;
                break;
            case Comparison::UnsignedLessEqual:
                result = a <= b;
                break;
            case Comparison::UnsignedGreater:
                result = a > b;
                break;
            case Comparison::UnsignedGreaterEqual:
                result = a >= b;
                break;
            default:
                break;
        }
        write(node.target, std::uint64_t{result});
    }
    void execute(const AllocateArray& node) {
        if (!node.rank || node.rank * wordSize > sp_ - fp_) throw Trap{};
        const auto header = 8 + node.rank * 4;
        if (header > hp_ - sp_) throw Trap{};
        const auto limit = (hp_ - sp_ - header) / wordSize;
        Array array;
        std::uint64_t total = 1;
        for (std::uint32_t i = 0; i < node.rank; ++i) {
            const auto length =
                word(memory_.at(sp_ - (node.rank - i) * wordSize));
            if (length > 0xffffffff) throw Trap{};
            array.dimensions.push_back(length);
            if (!length) total = 0;
        }
        for (const auto length : array.dimensions) {
            if (length && total > static_cast<std::uint64_t>(limit) / length)
                throw Trap{};
            total *= length;
        }
        hp_ -= header + total * wordSize;
        array.data = hp_ + header;
        for (std::uint64_t i = 0; i < total; ++i)
            memory_[array.data + i * wordSize] = std::uint64_t{0};
        arrays_[hp_] = array;
        write(node.target, static_cast<std::uint64_t>(hp_));
    }
    const Array& array(const Operand& operand) {
        const auto ref = word(read(operand));
        const auto found = arrays_.find(ref);
        if (found == arrays_.end()) throw Trap{};
        return found->second;
    }
    void execute(const ArrayLength& node) {
        const auto& value = array(node.array);
        if (node.dimension >= value.dimensions.size()) throw Trap{};
        write(node.target, value.dimensions[node.dimension]);
    }
    void execute(const ArrayAddress& node) {
        const auto& value = array(node.array);
        if (node.rank != value.dimensions.size() ||
            node.rank * wordSize > sp_ - fp_)
            throw Trap{};
        std::uint64_t index = 0;
        for (std::uint32_t i = 0; i < node.rank; ++i) {
            const auto item =
                word(memory_.at(sp_ - (node.rank - i) * wordSize));
            if (item >= value.dimensions[i]) throw Trap{};
            index = index * value.dimensions[i] + item;
        }
        write(node.target, value.data + index * wordSize);
    }
    template <typename T>
    void execute(const T&) {
        throw std::runtime_error("Unsupported instruction in test executor");
    }
};

void equivalent(const std::string& body, std::vector<std::string> input = {},
                const std::string& helpers = "") {
    const auto analysis = analyze(body, helpers);
    const auto raw = compile(analysis, false),
               optimized = compile(analysis, true);
    const auto before = Machine{}.run(raw, input),
               after = Machine{}.run(optimized, input);
    require(before.trapped == after.trapped && before.output == after.output &&
                before.inputs == after.inputs &&
                (before.trapped || before.result == after.result),
            "Optimization changed execution: " + body);
    std::ostringstream once, twice;
    writeAssembly(optimized, once);
    auto again = optimized;
    optimize(again);
    writeAssembly(again, twice);
    require(once.str() == twice.str(), "Optimization must reach a fixed point");
    require(bytes(optimized) <= bytes(raw),
            "Optimization unexpectedly increased Code size");
}

void checkConstantsAndErrors() {
    for (const std::string expression :
         {"20 + 22",
          "-7 / 3",
          "-7 // 3",
          "7 // -3",
          "-7 % 3",
          "(2147483647 + 1) / -1",
          "print((-9223372036854775807L - 1L) / -1L); 0",
          "print((-9223372036854775807L - 1L) % -1L); 0",
          "2147483647 + 1",
          "print(18446744073709551615U + 1U); 0",
          "~1",
          "5 & 3",
          "5 | 3",
          "5 ^ 3",
          "1 << 31",
          "print(1L << 63); 0",
          "-8 >> 2",
          "print(-8L >> 63); 0",
          "dim b as byte b = 300; b",
          "print(-1 < 1U); 0",
          "print(\"a\" == \"a\"); 0",
          "print(\"a\" != \"b\"); 0",
          "1 / 0; 42",
          "1 << 32; 42",
          "print(1L << 64); 0"})
        equivalent(expression);
    for (const std::string op : {"==", "!=", "<", "<=", ">", ">="}) {
        equivalent("print(-1 " + op + " 1); 0");
        equivalent("print(-1 " + op + " 1U); 0");
    }
    const auto program = compile(analyze("20 + 22"), true);
    require(count<Arithmetic64>(program) == 1 &&
                program.constants.size() == 2 &&
                std::get<std::uint64_t>(program.constants[0].value) == 20 &&
                std::get<std::uint64_t>(program.constants[1].value) == 22,
            "Constant expressions must retain their computation and operands");
}

void checkEffectsAndCopies() {
    equivalent("dim a as int a = input(); print(a + (a = 3)); a", {"6"});
    equivalent("dim a, b as int a = input(); b = a; a = input(); print(b); a",
               {"6", "9"});
    equivalent("dim a as int a = input(); a + 3; print(a); a", {"6"});
    equivalent("dim a as int a = 1; a = 2; print(a); a");
    equivalent("dim a as int a = input(); 10 / a; 42", {"0"});
    equivalent("dim a as int a = input(); 10 / a; 42", {"2"});
    equivalent("dim a as int a = input(); 1 << a; 42", {"32"});
    equivalent("dim a as int a = input(); 1 << a; 42", {"-1"});
    equivalent("dim a as int a = input(); 42", {"invalid"});
    equivalent("print(input() == \"yes\"); 0", {"yes"});
    equivalent("dim a as int a = input(); print(a); 0", {},
               "function unused() as int 3 end function");
    const auto dead =
        compile(analyze("dim a as int a = input(); a + 3; a"), true);
    require(count<Arithmetic64>(dead) == 1 && count<Move64>(dead) > 0 &&
                count<ParseInput>(dead) == 1,
            "Unused computations and local stores must remain inspectable");
    const auto overwritten =
        compile(analyze("dim a as int a = input(); a = 10; a = 20; a"), true);
    require(
        count<Move64>(overwritten) >= 3 && count<ParseInput>(overwritten) == 1,
        "Every assignment must retain its store for source-level stepping");
}

void checkFlowAndCalls() {
    equivalent("if false then print(99); end if 42");
    equivalent(
        "dim a as int a = 0; print(false and ((a = 1) > 0)); print(true or ((a "
        "= 2) > 0)); a");
    equivalent(
        "dim a as int a = input(); if a > 0 then a = 10; else a = 20; end if a",
        {"1"});
    equivalent(
        "dim a as int a = input(); if a > 0 then a = 10; else a = 20; end if a",
        {"-1"});
    equivalent(
        "dim i, sum as int i = 0; sum = 0; while i < 5 sum = sum + i; i = i + "
        "1; wend sum");
    equivalent("dim i as int i = 0; do i = i + 1; loop until i >= 3 i");
    equivalent(
        "dim i as int i = 0; while true i = i + 1; if i == 3 then break end if "
        "wend i");
    equivalent("print(helper(20, 22)); helper(1, 2)", {},
               "function helper(a as int, b as int) as int a + b end function");
    equivalent(
        "dim a as int a = input(); helper(a, a = 3)", {"6"},
        "function helper(a as int, b as int) as int a * 10 + b end function");
    equivalent("fib(8)", {},
               "function fib(n as int) as int if n < 2 then n end if fib(n - "
               "1) + fib(n - 2) end function");
    equivalent("if false then helper(); end if 42", {},
               "function helper() as int print(99); 0 end function");
    const auto conditionalCall =
        compile(analyze("if false then helper(); end if 42",
                        "function helper() as int 0 end function"),
                true);
    bool helper = false;
    for (const auto& fragment : conditionalCall.code)
        helper |= fragment.name == "helper_entry";
    require(helper && count<JumpIfNonzero>(conditionalCall) == 1 &&
                count<Call>(conditionalCall) == 2,
            "Constant conditions must retain both branches and their callees");
}

void checkCapacityAndMemory() {
    equivalent("dim a as int() a = array(3); a(0) = 7; print(a); a(0)");
    equivalent(
        "dim a as int(,) a = array(2, 3); a(1, 2) = 7; print(a); a(1, 2)");
    equivalent("dim a as int() a = array(3); a(5); 42");
    equivalent("dim a as int() a = array(-1); 42");
    equivalent(
        "dim a as int() a = array(1); a(0) = 1; print(a(0) + mutate(a)); a(0)",
        {}, "function mutate(a as int()) as int a(0) = 2; 2 end function");
    equivalent(
        "dim a as int() dim i as int a = array(5); i = 0; while i < 5 a(i) = i "
        "* 2; i = i + 1; wend print(a); a(4)");
    const auto analysis =
        analyze("if false then print(\"" + std::string(bankSize, 'x') +
                "\"); end if 42");
    const auto raw = fetor::generate(analysis, false);
    require(std::holds_alternative<std::vector<fetor::AnalysisError>>(raw),
            "Raw constants must exceed the bank");
    const auto optimized = fetor::generate(analysis, true);
    require(std::holds_alternative<std::vector<fetor::AnalysisError>>(optimized),
            "Jump cleanup must not hide oversized constants in a branch");

    auto arrays = compile(
        analyze("dim a as int() a = array(3); a(0) = 7; a(0); 42"), true);
    bool allocation = false, address = false, read = false, store = false;
    for (const auto& fragment : arrays.code)
        for (const auto& instruction : fragment.instructions) {
            allocation |=
                std::holds_alternative<AllocateArray>(instruction.data);
            address |= std::holds_alternative<ArrayAddress>(instruction.data);
            if (const auto* move = std::get_if<Move64>(&instruction.data)) {
                read |= std::holds_alternative<IndirectSlot>(move->value);
                store |= std::holds_alternative<IndirectSlot>(move->target);
            }
        }
    require(allocation && address && read && store,
            "Heap allocation, accesses and possibly failing reads must be "
            "retained");
}
}  // namespace

int main() {
    try {
        checkConstantsAndErrors();
        checkEffectsAndCopies();
        checkFlowAndCalls();
        checkCapacityAndMemory();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
