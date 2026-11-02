#include <algorithm>
#include <optional>
#include <set>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "fetor/ir.h"

namespace fetor::vm {
namespace {

// One description of explicit reads/writes, shared by propagation and liveness.
template <typename Data, typename Action>
void forEachRead(Data& data, Action action) {
    std::visit(
        [&](auto& node) {
            using T = std::decay_t<decltype(node)>;
            if constexpr (std::is_same_v<T, Arithmetic64> ||
                          std::is_same_v<T, Compare64>) {
                action(node.left);
                action(node.right);
            } else if constexpr (std::is_same_v<T, Move64> ||
                                 std::is_same_v<T, Negate64> ||
                                 std::is_same_v<T, BitNot64> ||
                                 std::is_same_v<T, ConvertInteger> ||
                                 std::is_same_v<T, Push64> ||
                                 std::is_same_v<T, SetRV64> ||
                                 std::is_same_v<T, Output>) {
                action(node.value);
            } else if constexpr (std::is_same_v<T, JumpIfNonzero>) {
                action(node.condition);
            } else if constexpr (std::is_same_v<T, CheckShift32>) {
                action(node.count);
            } else if constexpr (std::is_same_v<T, ArrayAddress> ||
                                 std::is_same_v<T, ArrayLength>) {
                action(node.array);
            } else {
                static_assert(
                    std::is_same_v<T, Initialize> || std::is_same_v<T, SetFP> ||
                        std::is_same_v<T, Jump> || std::is_same_v<T, Call> ||
                        std::is_same_v<T, Enter> || std::is_same_v<T, Return> ||
                        std::is_same_v<T, GetRV64> || std::is_same_v<T, Drop> ||
                        std::is_same_v<T, ReadLine> ||
                        std::is_same_v<T, ParseInput> ||
                        std::is_same_v<T, AllocateArray> ||
                        std::is_same_v<T, Halt>,
                    "Describe reads of new VM instructions");
            }
        },
        data);
}

std::optional<std::int32_t> definition(const InstructionData& data) {
    return std::visit(
        [](const auto& node) -> std::optional<std::int32_t> {
            using T = std::decay_t<decltype(node)>;
            if constexpr (std::is_same_v<T, Move64>) {
                if (const auto* slot = std::get_if<FrameSlot>(&node.target))
                    return slot->offset;
            } else if constexpr (std::is_same_v<T, Arithmetic64> ||
                                 std::is_same_v<T, Compare64> ||
                                 std::is_same_v<T, Negate64> ||
                                 std::is_same_v<T, BitNot64> ||
                                 std::is_same_v<T, ConvertInteger> ||
                                 std::is_same_v<T, GetRV64> ||
                                 std::is_same_v<T, ParseInput> ||
                                 std::is_same_v<T, AllocateArray> ||
                                 std::is_same_v<T, ArrayAddress> ||
                                 std::is_same_v<T, ArrayLength>) {
                return node.target.offset;
            }
            return std::nullopt;
        },
        data);
}

// Instruction-level CFG avoids adding a second public block representation.
// Calls have a continuation edge here; reachability also follows their callee.
struct Graph {
    std::vector<Instruction*> nodes;
    std::unordered_map<std::string, std::size_t> labels;
    std::vector<std::vector<std::size_t>> successors;
    std::vector<std::size_t> callees;
    std::vector<bool> leaders;

    explicit Graph(Program& program) {
        for (auto& fragment : program.code) {
            labels.emplace(fragment.name, nodes.size());
            for (auto& instruction : fragment.instructions)
                nodes.push_back(&instruction);
        }
        const auto size = nodes.size();
        successors.resize(size);
        callees.assign(size, size);
        leaders.assign(size, false);
        if (size) leaders[0] = true;
        const auto destination = [&](const CodeLabel& label) {
            const auto found = labels.find(label.name);
            return found == labels.end() ? size : found->second;
        };
        for (std::size_t i = 0; i < size; ++i) {
            const auto edge = [&](std::size_t target) {
                if (target < size) successors[i].push_back(target);
            };
            const auto leader = [&](std::size_t target) {
                if (target < size) leaders[target] = true;
            };
            const auto& data = nodes[i]->data;
            if (const auto* jump = std::get_if<Jump>(&data)) {
                edge(destination(jump->target));
                leader(destination(jump->target));
                leader(i + 1);
            } else if (const auto* branch = std::get_if<JumpIfNonzero>(&data)) {
                edge(destination(branch->target));
                edge(i + 1);
                leader(destination(branch->target));
                leader(i + 1);
            } else if (std::holds_alternative<Return>(data) ||
                       std::holds_alternative<Halt>(data)) {
                leader(i + 1);
            } else {
                edge(i + 1);
                if (const auto* call = std::get_if<Call>(&data)) {
                    callees[i] = destination(call->target);
                    leader(callees[i]);
                }
                if (std::holds_alternative<Enter>(data)) leader(i);
            }
        }
    }
};

bool eraseMarked(Program& program, const std::vector<bool>& removed) {
    bool changed = false;
    std::size_t index = 0;
    for (auto& fragment : program.code) {
        auto& code = fragment.instructions;
        code.erase(std::remove_if(code.begin(), code.end(),
                                  [&](const Instruction&) {
                                      const bool erase = removed[index++];
                                      changed |= erase;
                                      return erase;
                                  }),
                   code.end());
    }
    return changed;
}

class Constants {
   public:
    explicit Constants(Program& program) : program_(program) {
        for (const auto& constant : program.constants) {
            values_.emplace(constant.name, constant.value);
            names_.emplace(constant.value, constant.name);
        }
    }
    const ConstantValue* find(const ConstantRef& reference) const {
        const auto found = values_.find(reference.name);
        return found == values_.end() ? nullptr : &found->second;
    }
    ConstantRef intern(ConstantValue value, const SourceOrigin& origin) {
        const auto found = names_.find(value);
        if (found != names_.end()) return {found->second};
        // Keep generated names unique even when a previous pass removed
        // entries.
        std::string name;
        do {
            name = "const_" + std::to_string(nextName_++);
        } while (values_.count(name));
        program_.constants.push_back({name, value, origin});
        values_.emplace(name, value);
        names_.emplace(std::move(value), name);
        return {name};
    }

   private:
    Program& program_;
    std::unordered_map<std::string, ConstantValue> values_;
    std::unordered_map<ConstantValue, std::string> names_;
    std::size_t nextName_ = 0;
};

// A copy refers to the current value of another slot. Every write invalidates
// dependent copies, preserving snapshots such as a + (a = 3).
using Known =
    std::variant<std::monostate, FrameSlot, std::uint64_t, std::string>;
using Facts = std::unordered_map<std::int32_t, Known>;

Known known(const Operand& operand, const Facts& facts,
            const Constants& constants) {
    if (const auto* slot = std::get_if<FrameSlot>(&operand)) {
        const auto found = facts.find(slot->offset);
        return found == facts.end() ? Known{*slot} : found->second;
    }
    if (const auto* ref = std::get_if<ConstantRef>(&operand))
        if (const auto* value = constants.find(*ref))
            return std::visit([](const auto& value) -> Known { return value; },
                              *value);
    return {};
}

std::optional<std::uint64_t> number(const Operand& operand, const Facts& facts,
                                    const Constants& constants) {
    const auto value = known(operand, facts, constants);
    if (const auto* word = std::get_if<std::uint64_t>(&value)) return *word;
    return std::nullopt;
}

std::optional<std::uint64_t> arithmetic(Arithmetic operation, std::uint64_t a,
                                        std::uint64_t b) {
    constexpr std::uint64_t sign = std::uint64_t{1} << 63;
    switch (operation) {
        case Arithmetic::Add:
            return a + b;
        case Arithmetic::Subtract:
            return a - b;
        case Arithmetic::Multiply:
            return a * b;
        case Arithmetic::BitAnd:
            return a & b;
        case Arithmetic::BitOr:
            return a | b;
        case Arithmetic::BitXor:
            return a ^ b;
        case Arithmetic::UnsignedDivide:
            if (b) return a / b;
            break;
        case Arithmetic::UnsignedRemainder:
            if (b) return a % b;
            break;
        case Arithmetic::SignedDivide:
        case Arithmetic::SignedFloorDivide:
        case Arithmetic::SignedRemainder: {
            if (!b) break;
            const bool negativeA = (a & sign) != 0, negativeB = (b & sign) != 0;
            const auto magnitudeA = negativeA ? 0 - a : a;
            const auto magnitudeB = negativeB ? 0 - b : b;
            const auto quotient = magnitudeA / magnitudeB;
            const auto remainder = magnitudeA % magnitudeB;
            if (operation == Arithmetic::SignedRemainder)
                return negativeA ? 0 - remainder : remainder;
            auto result = negativeA != negativeB ? 0 - quotient : quotient;
            if (operation == Arithmetic::SignedFloorDivide &&
                negativeA != negativeB && remainder)
                --result;
            return result;
        }
        case Arithmetic::ShiftLeft:
            if (b < 64) return a << b;
            break;
        case Arithmetic::UnsignedShiftRight:
            if (b < 64) return a >> b;
            break;
        case Arithmetic::SignedShiftRight:
            if (b < 64)
                return (a >> b) |
                       ((a & sign) && b ? ~std::uint64_t{0} << (64 - b) : 0);
            break;
    }
    return std::nullopt;  // Preserve invalid operations and their runtime
                          // errors.
}

std::optional<std::uint64_t> fold(const InstructionData& data,
                                  const Facts& facts,
                                  const Constants& constants) {
    return std::visit(
        [&](const auto& node) -> std::optional<std::uint64_t> {
            using T = std::decay_t<decltype(node)>;
            if constexpr (std::is_same_v<T, Arithmetic64>) {
                const auto a = number(node.left, facts, constants),
                           b = number(node.right, facts, constants);
                if (a && b) return arithmetic(node.operation, *a, *b);
            } else if constexpr (std::is_same_v<T, Negate64> ||
                                 std::is_same_v<T, BitNot64> ||
                                 std::is_same_v<T, ConvertInteger>) {
                const auto a = number(node.value, facts, constants);
                if (!a) return std::nullopt;
                if constexpr (std::is_same_v<T, Negate64>)
                    return 0 - *a;
                else if constexpr (std::is_same_v<T, BitNot64>)
                    return ~*a;
                else {
                    if (node.format == IntegerFormat::Byte) return *a & 0xff;
                    const auto low = *a & 0xffffffff;
                    return node.format == IntegerFormat::Signed32 &&
                                   (low & 0x80000000)
                               ? low | 0xffffffff00000000
                               : low;
                }
            } else if constexpr (std::is_same_v<T, Compare64>) {
                const auto left = known(node.left, facts, constants),
                           right = known(node.right, facts, constants);
                if (node.comparison == Comparison::TextEqual ||
                    node.comparison == Comparison::TextNotEqual) {
                    const auto* a = std::get_if<std::string>(&left);
                    const auto* b = std::get_if<std::string>(&right);
                    if (a && b)
                        return node.comparison == Comparison::TextEqual
                                   ? *a == *b
                                   : *a != *b;
                    return std::nullopt;
                }
                const auto* a = std::get_if<std::uint64_t>(&left);
                const auto* b = std::get_if<std::uint64_t>(&right);
                if (!a || !b) return std::nullopt;
                const auto signedA = *a ^ (std::uint64_t{1} << 63),
                           signedB = *b ^ (std::uint64_t{1} << 63);
                switch (node.comparison) {
                    case Comparison::Equal:
                        return *a == *b;
                    case Comparison::NotEqual:
                        return *a != *b;
                    case Comparison::SignedLess:
                        return signedA < signedB;
                    case Comparison::SignedLessEqual:
                        return signedA <= signedB;
                    case Comparison::SignedGreater:
                        return signedA > signedB;
                    case Comparison::SignedGreaterEqual:
                        return signedA >= signedB;
                    case Comparison::UnsignedLess:
                        return *a < *b;
                    case Comparison::UnsignedLessEqual:
                        return *a <= *b;
                    case Comparison::UnsignedGreater:
                        return *a > *b;
                    case Comparison::UnsignedGreaterEqual:
                        return *a >= *b;
                    default:
                        break;
                }
            }
            return std::nullopt;
        },
        data);
}

bool rewrite(Operand& operand, const Facts& facts, Constants& constants,
             const SourceOrigin& origin) {
    if (auto* indirect = std::get_if<IndirectSlot>(&operand)) {
        const auto value = known(indirect->address, facts, constants);
        if (const auto* slot = std::get_if<FrameSlot>(&value))
            if (slot->offset != indirect->address.offset) {
                indirect->address = *slot;
                return true;
            }
        return false;
    }
    const auto value = known(operand, facts, constants);
    if (const auto* slot = std::get_if<FrameSlot>(&value)) {
        const auto* current = std::get_if<FrameSlot>(&operand);
        if (current && current->offset == slot->offset) return false;
        operand = *slot;
        return true;
    }
    std::optional<ConstantRef> replacement;
    if (const auto* word = std::get_if<std::uint64_t>(&value))
        replacement = constants.intern(*word, origin);
    if (const auto* text = std::get_if<std::string>(&value))
        replacement = constants.intern(*text, origin);
    if (!replacement) return false;
    if (const auto* current = std::get_if<ConstantRef>(&operand))
        if (current->name == replacement->name) return false;
    operand = *replacement;
    return true;
}

bool propagateAndFold(Program& program) {
    Graph graph(program);
    Constants constants(program);
    Facts facts;
    bool changed = false;
    std::vector<bool> removed(graph.nodes.size(), false);
    for (std::size_t i = 0; i < graph.nodes.size(); ++i) {
        if (graph.leaders[i]) facts.clear();
        auto& instruction = *graph.nodes[i];
        auto& data = instruction.data;
        forEachRead(data, [&](Operand& operand) {
            changed |= rewrite(operand, facts, constants, instruction.origin);
        });
        if (auto* move = std::get_if<Move64>(&data)) {
            if (auto* address = std::get_if<IndirectSlot>(&move->target)) {
                Operand operand = *address;
                changed |=
                    rewrite(operand, facts, constants, instruction.origin);
                *address = std::get<IndirectSlot>(operand);
            } else if (const auto* source =
                           std::get_if<FrameSlot>(&move->value)) {
                if (source->offset ==
                    std::get<FrameSlot>(move->target).offset) {
                    removed[i] = true;
                    continue;
                }
            }
        }
        if (const auto result = fold(data, facts, constants)) {
            data = Move64{FrameSlot{*definition(data)},
                          constants.intern(*result, instruction.origin)};
            changed = true;
        }
        if (const auto* branch = std::get_if<JumpIfNonzero>(&data)) {
            if (const auto condition =
                    number(branch->condition, facts, constants)) {
                if (*condition)
                    data = Jump{branch->target};
                else
                    removed[i] = true;
                changed = true;
            }
        } else if (const auto* check = std::get_if<CheckShift32>(&data)) {
            if (const auto count = number(check->count, facts, constants);
                count && *count < 32)
                removed[i] = true;
        }
        Known value;
        if (const auto* move = std::get_if<Move64>(&data))
            value = known(move->value, facts, constants);
        if (const auto target = definition(data)) {
            for (auto it = facts.begin(); it != facts.end();) {
                const auto* copy = std::get_if<FrameSlot>(&it->second);
                if (it->first == *target || (copy && copy->offset == *target))
                    it = facts.erase(it);
                else
                    ++it;
            }
            if (!std::holds_alternative<std::monostate>(value))
                facts[*target] = std::move(value);
        }
        const auto* move = std::get_if<Move64>(&data);
        if (std::holds_alternative<Call>(data) ||
            std::holds_alternative<ReadLine>(data) ||
            std::holds_alternative<Initialize>(data) ||
            std::holds_alternative<SetFP>(data) ||
            (move && std::holds_alternative<IndirectSlot>(move->target)))
            facts.clear();
    }
    return eraseMarked(program, removed) || changed;
}

bool removeFallthroughJumps(Program& program) {
    bool changed = false;
    for (std::size_t i = 0; i + 1 < program.code.size(); ++i) {
        auto& instructions = program.code[i].instructions;
        if (instructions.empty()) continue;
        const auto* jump = std::get_if<Jump>(&instructions.back().data);
        if (jump && jump->target.name == program.code[i + 1].name) {
            instructions.pop_back();
            changed = true;
        }
    }
    return changed;
}

bool threadJumps(Program& program) {
    Graph graph(program);
    bool changed = false;
    for (auto* instruction : graph.nodes) {
        CodeLabel* target = nullptr;
        if (auto* jump = std::get_if<Jump>(&instruction->data))
            target = &jump->target;
        if (auto* branch = std::get_if<JumpIfNonzero>(&instruction->data))
            target = &branch->target;
        if (!target) continue;
        auto name = target->name;
        std::unordered_set<std::string> visited;
        bool cycle = false;
        while (true) {
            if (!visited.insert(name).second) {
                cycle = true;
                break;
            }
            const auto found = graph.labels.find(name);
            if (found == graph.labels.end() ||
                found->second >= graph.nodes.size())
                break;
            const auto* jump =
                std::get_if<Jump>(&graph.nodes[found->second]->data);
            if (!jump) break;
            name = jump->target.name;
        }
        if (cycle || name == target->name) continue;
        target->name = std::move(name);
        changed = true;
    }
    return changed;
}

bool removeUnreachable(Program& program) {
    Graph graph(program);
    std::vector<bool> reachable(graph.nodes.size(), false);
    std::vector<std::size_t> work;
    if (!graph.nodes.empty()) work.push_back(0);
    while (!work.empty()) {
        const auto i = work.back();
        work.pop_back();
        if (reachable[i]) continue;
        reachable[i] = true;
        for (const auto next : graph.successors[i]) work.push_back(next);
        if (graph.callees[i] < graph.nodes.size())
            work.push_back(graph.callees[i]);
    }
    for (std::size_t i = 0; i < reachable.size(); ++i)
        reachable[i] = !reachable[i];
    return eraseMarked(program, reachable);
}

std::set<std::int32_t> reads(const InstructionData& data) {
    std::set<std::int32_t> slots;
    forEachRead(data, [&](const Operand& operand) {
        if (const auto* slot = std::get_if<FrameSlot>(&operand))
            slots.insert(slot->offset);
        if (const auto* indirect = std::get_if<IndirectSlot>(&operand))
            slots.insert(indirect->address.offset);
    });
    if (const auto* move = std::get_if<Move64>(&data))
        if (const auto* indirect = std::get_if<IndirectSlot>(&move->target))
            slots.insert(indirect->address.offset);
    return slots;
}

bool removable(const InstructionData& data, const Constants& constants) {
    if (!definition(data)) return false;
    bool indirect = false;
    forEachRead(data, [&](const Operand& operand) {
        indirect |= std::holds_alternative<IndirectSlot>(operand);
    });
    if (indirect) return false;  // An unused heap read can still fail.
    if (std::holds_alternative<Move64>(data) ||
        std::holds_alternative<Negate64>(data) ||
        std::holds_alternative<BitNot64>(data) ||
        std::holds_alternative<ConvertInteger>(data) ||
        std::holds_alternative<GetRV64>(data))
        return true;
    if (const auto* comparison = std::get_if<Compare64>(&data))
        return comparison->comparison != Comparison::TextEqual &&
               comparison->comparison != Comparison::TextNotEqual;
    if (const auto* node = std::get_if<Arithmetic64>(&data)) {
        switch (node->operation) {
            case Arithmetic::UnsignedDivide:
            case Arithmetic::SignedDivide:
            case Arithmetic::SignedFloorDivide:
            case Arithmetic::UnsignedRemainder:
            case Arithmetic::SignedRemainder: {
                const auto divisor = number(node->right, {}, constants);
                return divisor && *divisor != 0;
            }
            case Arithmetic::ShiftLeft:
            case Arithmetic::UnsignedShiftRight:
            case Arithmetic::SignedShiftRight: {
                const auto count = number(node->right, {}, constants);
                return count && *count < 64;
            }
            default:
                return true;
        }
    }
    return false;
}

bool eliminateDead(Program& program) {
    // Generated IR never exposes stack addresses to heap operands or callees.
    // Each call preserves its caller's frame, so its CFG edge is continuation.
    Graph graph(program);
    Constants constants(program);
    const auto size = graph.nodes.size();
    std::vector<std::set<std::int32_t>> liveIn(size), liveOut(size), used(size);
    std::vector<std::optional<std::int32_t>> defined(size);
    std::vector<bool> pure(size);
    for (std::size_t i = 0; i < size; ++i) {
        used[i] = reads(graph.nodes[i]->data);
        defined[i] = definition(graph.nodes[i]->data);
        pure[i] = removable(graph.nodes[i]->data, constants);
    }
    bool changed;
    do {
        changed = false;
        for (std::size_t i = size; i-- > 0;) {
            std::set<std::int32_t> out;
            for (const auto next : graph.successors[i])
                out.insert(liveIn[next].begin(), liveIn[next].end());
            auto in = out;
            // Dead pure instructions do not make their operands live. This
            // removes whole unused chains, including mutually dead loop values.
            if (!(pure[i] && !out.count(*defined[i]))) {
                if (defined[i]) in.erase(*defined[i]);
                in.insert(used[i].begin(), used[i].end());
            }
            changed |= in != liveIn[i];
            liveIn[i] = std::move(in);
            liveOut[i] = std::move(out);
        }
    } while (changed);
    std::vector<bool> removed(size);
    for (std::size_t i = 0; i < size; ++i)
        removed[i] = pure[i] && !liveOut[i].count(*defined[i]);
    return eraseMarked(program, removed);
}

bool mergeFragments(Program& program) {
    std::unordered_set<std::string> targets;
    for (const auto& fragment : program.code)
        for (const auto& instruction : fragment.instructions) {
            const auto& data = instruction.data;
            if (const auto* jump = std::get_if<Jump>(&data))
                targets.insert(jump->target.name);
            if (const auto* branch = std::get_if<JumpIfNonzero>(&data))
                targets.insert(branch->target.name);
            if (const auto* call = std::get_if<Call>(&data))
                targets.insert(call->target.name);
        }
    std::vector<CodeFragment> merged;
    bool changed = false;
    for (auto& fragment : program.code) {
        if (!merged.empty() && !targets.count(fragment.name)) {
            auto& destination = merged.back().instructions;
            for (auto& instruction : fragment.instructions)
                destination.push_back(std::move(instruction));
            changed = true;
        } else
            merged.push_back(std::move(fragment));
    }
    program.code = std::move(merged);
    return changed;
}

void pruneConstants(Program& program) {
    std::unordered_set<std::string> used;
    for (const auto& fragment : program.code)
        for (const auto& instruction : fragment.instructions)
            forEachRead(instruction.data, [&](const Operand& operand) {
                if (const auto* ref = std::get_if<ConstantRef>(&operand))
                    used.insert(ref->name);
            });
    auto& constants = program.constants;
    constants.erase(std::remove_if(constants.begin(), constants.end(),
                                   [&](const ConstantData& constant) {
                                       return !used.count(constant.name);
                                   }),
                    constants.end());
}

}  // namespace

void optimize(Program& program) {
    bool changed;
    do {
        changed = removeFallthroughJumps(program);
        changed |= propagateAndFold(program);
        changed |= threadJumps(program);
        changed |= removeUnreachable(program);
        changed |= eliminateDead(program);
        changed |= mergeFragments(program);
    } while (changed);
    pruneConstants(program);
}

}  // namespace fetor::vm
