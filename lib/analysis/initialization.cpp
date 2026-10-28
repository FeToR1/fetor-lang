#include "initialization.h"

#include <algorithm>
#include <iterator>
#include <set>
#include <unordered_set>
#include <utility>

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
        std::vector<BlockId> reachable{graph_.entry};
        std::vector<bool> seen(graph_.blocks.size());
        seen[graph_.entry] = true;
        for (std::size_t i = 0; i < reachable.size(); ++i) {
            const auto id = reachable[i];
            auto connect = [&](BlockId target, bool trueEdge) {
                predecessors_[target].push_back({id, trueEdge});
                if (!seen[target]) {
                    seen[target] = true;
                    reachable.push_back(target);
                }
            };
            const auto& block = graph_.blocks[id].terminator;
            if (const auto* computation = std::get_if<Computation>(&block)) {
                collect(*computation->operation);
                connect(computation->target, true);
            } else if (const auto* branch = std::get_if<Branch>(&block)) {
                collect(*branch->condition);
                connect(branch->trueTarget, true);
                connect(branch->falseTarget, false);
            } else if (const auto* jump = std::get_if<Jump>(&block)) {
                connect(jump->target, true);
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
        if (operation.localId) universe_.insert(*operation.localId);
        for (const auto& operand : operation.operands) collect(*operand);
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
        if (const auto* computation = std::get_if<Computation>(&block)) {
            state = evaluate(*computation->operation, std::move(state)).after();
        } else if (const auto* branch = std::get_if<Branch>(&block)) {
            return evaluate(*branch->condition, std::move(state));
        } else if (const auto* result = std::get_if<Return>(&block)) {
            state = evaluate(*result->value, std::move(state)).after();
        }
        return {state, state};
    }
    State store(const Op& target, State state) {
        if (target.kind == OpKind::Name) {
            state.insert(*target.localId);
            return state;
        }
        // An array element's address reads the array and evaluates its indices.
        return evaluate(target, std::move(state)).after();
    }
    Flow evaluate(const Op& operation, State state) {
        if (operation.kind == OpKind::Declare) {
            // A declaration starts a fresh local lifetime on every loop
            // iteration.
            for (const auto& name : operation.operands)
                state.erase(*name->localId);
        } else if (operation.kind == OpKind::Name) {
            if (reporting_ && operation.localId &&
                !state.count(*operation.localId) &&
                reported_.insert(&operation).second)
                errors_.push_back({graph_.sourceName, operation.location,
                                   "Variable '" + operation.value +
                                       "' may be read before initialization"});
        } else if (operation.operatorKind == Operator::Assign) {
            auto rhs = evaluate(*operation.operands.at(1), std::move(state));
            const auto& target = *operation.operands.at(0);
            return {store(target, std::move(rhs.whenTrue)),
                    store(target, std::move(rhs.whenFalse))};
        } else if (operation.operatorKind == Operator::Not) {
            auto flow = evaluate(*operation.operands.at(0), std::move(state));
            return {std::move(flow.whenFalse), std::move(flow.whenTrue)};
        } else if (operation.operatorKind == Operator::And ||
                   operation.operatorKind == Operator::Or) {
            auto flow = evaluate(*operation.operands.at(0), std::move(state));
            for (std::size_t i = 1; i < operation.operands.size(); ++i) {
                const bool conjunction =
                    operation.operatorKind == Operator::And;
                auto rhs =
                    evaluate(*operation.operands[i],
                             conjunction ? flow.whenTrue : flow.whenFalse);
                flow = conjunction
                           ? Flow{std::move(rhs.whenTrue),
                                  intersect(flow.whenFalse, rhs.whenFalse)}
                           : Flow{intersect(flow.whenTrue, rhs.whenTrue),
                                  std::move(rhs.whenFalse)};
            }
            return flow;
        } else {
            // Ordinary operands, call arguments, and index operands run left to
            // right.
            for (const auto& operand : operation.operands)
                state = evaluate(*operand, std::move(state)).after();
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
