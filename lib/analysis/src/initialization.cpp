#include "initialization.h"

#include <algorithm>
#include <iterator>
#include <set>
#include <unordered_set>
#include <utility>

#include "cfg_traversal.h"
#include "fetor/utils/overloaded.h"

namespace fetor::detail {
namespace {

using State = std::set<LocalId>;

State intersect(const State& left, const State& right) {
    State result;
    std::set_intersection(left.begin(), left.end(), right.begin(), right.end(),
                          std::inserter(result, result.end()));
    return result;
}

struct Flow {
    State whenTrue;
    State whenFalse;
    State after() const { return intersect(whenTrue, whenFalse); }
    bool operator!=(const Flow& other) const {
        return whenTrue != other.whenTrue || whenFalse != other.whenFalse;
    }
};

struct Predecessor {
    BlockId block;
    bool trueEdge;
};

class InitializationChecker {
   public:
    InitializationChecker(const FunctionCFG& graph,
                          std::vector<AnalysisError>& errors)
        : graph_(graph), errors_(errors), predecessors_(graph.blocks.size()) {}

    std::vector<State> check() {
        parameters_.insert(graph_.parameterIds.begin(),
                           graph_.parameterIds.end());
        universe_ = parameters_;
        const auto reachable = reachableBlocks(graph_);
        for (const auto id : reachable) {
            const auto& basicBlock = graph_.blocks[id];
            forEachTarget(basicBlock, [&](BlockId target, bool trueEdge) {
                predecessors_[target].push_back({id, trueEdge});
            });
            std::visit([&](const auto& node) { collect(node); },
                       basicBlock.terminator);
        }
        outputs_.assign(graph_.blocks.size(), Flow{universe_, universe_});
        bool changed;
        do {
            changed = false;
            for (const auto id : reachable) {
                auto flow = transfer(id, input(id));
                if (flow != outputs_[id]) {
                    outputs_[id] = std::move(flow);
                    changed = true;
                }
            }
        } while (changed);
        // Report only after the must-analysis reaches its fixed point.
        reporting_ = true;
        for (const auto id : reachable) transfer(id, input(id));
        std::vector<State> result(graph_.blocks.size());
        for (const auto id : reachable) result[id] = input(id);
        return result;
    }

   private:
    const FunctionCFG& graph_;
    std::vector<AnalysisError>& errors_;
    std::vector<std::vector<Predecessor>> predecessors_;
    std::vector<Flow> outputs_;
    State universe_;
    State parameters_;
    bool reporting_ = false;
    std::unordered_set<const Op*> reported_;

    void collect(const Op& operation) {
        if (const auto* local = std::get_if<LocalBinding>(&operation.data))
            universe_.insert(local->id);
        if (const auto* assignment = std::get_if<AssignOp>(&operation.data))
            if (const auto* local =
                    std::get_if<LocalBinding>(&assignment->target))
                universe_.insert(local->id);
        forEachOperand(operation, [&](const Op& operand) { collect(operand); });
    }
    void collect(const OpPtr& operation) { collect(*operation); }
    void collect(const LocalDeclaration& declaration) {
        for (const auto& local : declaration.variables)
            universe_.insert(local.id);
    }
    void collect(const Execute& execution) {
        std::visit([&](const auto& node) { collect(node); },
                   execution.statement);
    }
    void collect(const Branch& branch) { collect(branch.condition); }
    void collect(const Return& result) { collect(result.value); }
    void collect(const PrintValue& print) {
        collect(print.value);
        if (print.newline) collect(print.newline);
    }
    void collect(const Exit&) {}
    void collect(const Jump&) {}

    State input(BlockId id) const {
        if (id == graph_.entry) return parameters_;
        auto result = universe_;
        for (const auto& predecessor : predecessors_[id]) {
            const auto& flow = outputs_[predecessor.block];
            result = intersect(
                result, predecessor.trueEdge ? flow.whenTrue : flow.whenFalse);
        }
        return result;
    }
    Flow transfer(BlockId id, State state) {
        return std::visit(
            [&](const auto& node) { return transfer(node, std::move(state)); },
            graph_.blocks[id].terminator);
    }
    Flow transfer(const Execute& execution, State state) {
        return std::visit(
            [&](const auto& node) { return transfer(node, std::move(state)); },
            execution.statement);
    }
    Flow transfer(const LocalDeclaration& declaration, State state) {
        // Each declaration starts a fresh local lifetime, also in loops.
        for (const auto& local : declaration.variables) state.erase(local.id);
        return {state, state};
    }
    Flow transfer(const OpPtr& operation, State state) {
        state = evaluate(*operation, std::move(state)).after();
        return {state, state};
    }
    Flow transfer(const Branch& branch, State state) {
        return evaluate(*branch.condition, std::move(state));
    }
    Flow transfer(const Return& result, State state) {
        return transfer(result.value, std::move(state));
    }
    Flow transfer(const PrintValue& print, State state) {
        auto flow = transfer(print.value, std::move(state));
        return print.newline ? transfer(print.newline, flow.after()) : flow;
    }
    Flow transfer(const Exit&, State state) { return {state, state}; }
    Flow transfer(const Jump&, State state) { return {state, state}; }

    State store(const AssignOp::Target& target, State state) {
        return std::visit(
            Overloaded{
                [&](const LocalBinding& local) {
                    state.insert(local.id);
                    return state;
                },
                [&](const IndexOp& index) {
                    // An element's address reads the array and its indices.
                    return evaluateOperands(index, std::move(state)).after();
                },
            },
            target);
    }
    Flow evaluate(const Op& operation, State state) {
        const auto evaluateNode = Overloaded{
            [&](const LocalBinding& local) {
                return readLocal(local, operation, std::move(state));
            },
            [&](const auto& node) { return evaluate(node, std::move(state)); },
        };
        return std::visit(evaluateNode, operation.data);
    }
    Flow readLocal(const LocalBinding& local, const Op& operation,
                   State state) {
        if (reporting_ && !state.count(local.id) &&
            reported_.insert(&operation).second)
            errors_.push_back({graph_.sourceName, operation.location,
                               "Variable '" + local.name +
                                   "' may be read before initialization"});
        return {state, state};
    }
    Flow evaluate(const LiteralOp&, State state) { return {state, state}; }
    Flow evaluate(const InputOp&, State state) { return {state, state}; }
    Flow evaluate(const ConvertOp& conversion, State state) {
        return evaluate(*conversion.value, std::move(state));
    }
    Flow evaluate(const ArrayOp& array, State state) {
        return evaluateOperands(array, std::move(state));
    }
    Flow evaluate(const AssignOp& assignment, State state) {
        auto rhs = evaluate(*assignment.value, std::move(state));
        return {store(assignment.target, std::move(rhs.whenTrue)),
                store(assignment.target, std::move(rhs.whenFalse))};
    }
    Flow evaluate(const UnaryOp& unary, State state) {
        auto flow = evaluate(*unary.operand, std::move(state));
        if (unary.operation == UnaryOperator::Not)
            return {std::move(flow.whenFalse), std::move(flow.whenTrue)};
        state = flow.after();
        return {state, state};
    }
    Flow evaluate(const ChainOp& chain, State state) {
        if (chain.operation != BinaryOperator::And &&
            chain.operation != BinaryOperator::Or)
            return evaluateOperands(chain, std::move(state));
        auto flow = evaluate(*chain.first, std::move(state));
        const bool conjunction = chain.operation == BinaryOperator::And;
        chain.forEachTail([&](const Op& operand) {
            auto rhs =
                evaluate(operand, conjunction ? flow.whenTrue : flow.whenFalse);
            flow = conjunction ? Flow{std::move(rhs.whenTrue),
                                      intersect(flow.whenFalse, rhs.whenFalse)}
                               : Flow{intersect(flow.whenTrue, rhs.whenTrue),
                                      std::move(rhs.whenFalse)};
        });
        return flow;
    }
    Flow evaluate(const IndexOp& index, State state) {
        return evaluateOperands(index, std::move(state));
    }
    Flow evaluate(const CallOp& call, State state) {
        return evaluateOperands(call, std::move(state));
    }
    template <typename Node>
    Flow evaluateOperands(const Node& node, State state) {
        // Ordinary operands, arguments, and indices run left to right.
        forEachOperand(node, [&](const Op& operand) {
            state = evaluate(operand, std::move(state)).after();
        });
        return {state, state};
    }
};

}  // namespace

std::vector<std::set<LocalId>> checkInitialization(
    const FunctionCFG& graph, std::vector<AnalysisError>& errors) {
    return InitializationChecker(graph, errors).check();
}

}  // namespace fetor::detail
