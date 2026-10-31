#include "initialization.h"

#include <algorithm>
#include <iterator>
#include <set>
#include <unordered_set>
#include <utility>

#include "cfg_traversal.h"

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

    void check() {
        parameters_.insert(graph_.parameterIds.begin(),
                           graph_.parameterIds.end());
        universe_ = parameters_;
        const auto reachable = reachableBlocks(graph_);
        for (const auto id : reachable) {
            const auto& basicBlock = graph_.blocks[id];
            forEachTarget(basicBlock, [&](BlockId target, bool trueEdge) {
                predecessors_[target].push_back({id, trueEdge});
            });
            const auto& block = basicBlock.terminator;
            if (const auto* statement = std::get_if<Execute>(&block)) {
                if (const auto* declaration =
                        std::get_if<LocalDeclaration>(&statement->statement)) {
                    for (const auto& local : declaration->variables)
                        universe_.insert(local.id);
                } else {
                    collect(*std::get<OpPtr>(statement->statement));
                }
            } else if (const auto* branch = std::get_if<Branch>(&block)) {
                collect(*branch->condition);
            } else if (const auto* result = std::get_if<Return>(&block)) {
                collect(*result->value);
            }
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
        const auto& block = graph_.blocks[id].terminator;
        if (const auto* statement = std::get_if<Execute>(&block)) {
            if (const auto* declaration =
                    std::get_if<LocalDeclaration>(&statement->statement)) {
                // Each declaration starts a fresh local lifetime, also in
                // loops.
                for (const auto& local : declaration->variables)
                    state.erase(local.id);
            } else {
                state = evaluate(*std::get<OpPtr>(statement->statement),
                                 std::move(state))
                            .after();
            }
        } else if (const auto* branch = std::get_if<Branch>(&block)) {
            return evaluate(*branch->condition, std::move(state));
        } else if (const auto* result = std::get_if<Return>(&block)) {
            state = evaluate(*result->value, std::move(state)).after();
        }
        return {state, state};
    }
    State store(const AssignOp::Target& target, State state) {
        if (const auto* local = std::get_if<LocalBinding>(&target)) {
            state.insert(local->id);
            return state;
        }
        // An array element's address reads the array and evaluates its indices.
        forEachOperand(std::get<IndexOp>(target), [&](const Op& operand) {
            state = evaluate(operand, std::move(state)).after();
        });
        return state;
    }
    Flow evaluate(const Op& operation, State state) {
        if (const auto* local = std::get_if<LocalBinding>(&operation.data)) {
            if (reporting_ && !state.count(local->id) &&
                reported_.insert(&operation).second)
                errors_.push_back({graph_.sourceName, operation.location,
                                   "Variable '" + local->name +
                                       "' may be read before initialization"});
        } else if (const auto* assignment =
                       std::get_if<AssignOp>(&operation.data)) {
            auto rhs = evaluate(*assignment->value, std::move(state));
            return {store(assignment->target, std::move(rhs.whenTrue)),
                    store(assignment->target, std::move(rhs.whenFalse))};
        } else if (const auto* unary = std::get_if<UnaryOp>(&operation.data);
                   unary && unary->operation == UnaryOperator::Not) {
            auto flow = evaluate(*unary->operand, std::move(state));
            return {std::move(flow.whenFalse), std::move(flow.whenTrue)};
        } else if (const auto* chain = std::get_if<ChainOp>(&operation.data);
                   chain && (chain->operation == BinaryOperator::And ||
                             chain->operation == BinaryOperator::Or)) {
            auto flow = evaluate(*chain->first, std::move(state));
            auto combine = [&](const Op& operand) {
                const bool conjunction =
                    chain->operation == BinaryOperator::And;
                auto rhs = evaluate(
                    operand, conjunction ? flow.whenTrue : flow.whenFalse);
                flow = conjunction
                           ? Flow{std::move(rhs.whenTrue),
                                  intersect(flow.whenFalse, rhs.whenFalse)}
                           : Flow{intersect(flow.whenTrue, rhs.whenTrue),
                                  std::move(rhs.whenFalse)};
            };
            chain->forEachTail(combine);
            return flow;
        } else {
            // Ordinary operands, call arguments, and index operands run left to
            // right.
            forEachOperand(operation, [&](const Op& operand) {
                state = evaluate(operand, std::move(state)).after();
            });
        }
        return {state, state};
    }
};

}  // namespace

void checkInitialization(const FunctionCFG& graph,
                         std::vector<AnalysisError>& errors) {
    InitializationChecker(graph, errors).check();
}

}  // namespace fetor::detail
