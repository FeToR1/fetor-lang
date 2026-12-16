#pragma once

#include <stdexcept>

#include "fetor/cfg.h"

namespace fetor::detail {

// Accepts const or mutable blocks, allowing targets to be read or renumbered.
// The second argument is false only for a branch's false edge.
template <typename Block, typename Action>
void forEachTarget(Block& block, Action&& action) {
    if (auto* statement = std::get_if<Execute>(&block.terminator)) {
        action(statement->target, true);
    } else if (auto* jump = std::get_if<Jump>(&block.terminator)) {
        action(jump->target, true);
    } else if (auto* branch = std::get_if<Branch>(&block.terminator)) {
        action(branch->trueTarget, true);
        action(branch->falseTarget, false);
    }
}

inline void validateCFG(const FunctionCFG& graph) {
    const auto validTarget = [&](BlockId target) {
        return index(target) < graph.blocks.size();
    };
    if (!graph.function || !validTarget(graph.entry))
        throw std::logic_error("CFG needs a function and a valid entry block");
    for (const auto& block : graph.blocks) {
        forEachTarget(block, [&](BlockId target, bool) {
            if (!validTarget(target))
                throw std::logic_error("CFG edge is outside its function");
        });
        if (const auto* branch = std::get_if<Branch>(&block.terminator);
            branch && !branch->condition)
            throw std::logic_error("CFG branch needs a condition");
        if (const auto* result = std::get_if<Return>(&block.terminator);
            result && !result->value)
            throw std::logic_error("CFG return needs a value");
        if (const auto* execution = std::get_if<Execute>(&block.terminator)) {
            const auto* operation = std::get_if<OpPtr>(&execution->statement);
            if (operation && !*operation)
                throw std::logic_error("CFG execution needs an operation");
        }
    }
}

// The graph must have a valid entry and block targets.
inline std::vector<BlockId> reachableBlocks(const FunctionCFG& graph) {
    std::vector<BlockId> order{graph.entry};
    std::vector<bool> seen(graph.blocks.size());
    seen[index(graph.entry)] = true;
    for (std::size_t i = 0; i < order.size(); ++i) {
        forEachTarget(graph.blocks[index(order[i])], [&](BlockId target, bool) {
            if (!seen[index(target)]) {
                seen[index(target)] = true;
                order.push_back(target);
            }
        });
    }
    return order;
}

}  // namespace fetor::detail
