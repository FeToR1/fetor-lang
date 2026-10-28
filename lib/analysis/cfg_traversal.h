#pragma once

#include "fetor/cfg.h"

namespace fetor::detail {

// Accepts const or mutable blocks, allowing targets to be read or renumbered.
// The second argument is false only for a branch's false edge.
template <typename Block, typename Action>
void forEachTarget(Block& block, Action action) {
    if (auto* computation = std::get_if<Computation>(&block.terminator)) {
        action(computation->target, true);
    } else if (auto* jump = std::get_if<Jump>(&block.terminator)) {
        action(jump->target, true);
    } else if (auto* branch = std::get_if<Branch>(&block.terminator)) {
        action(branch->trueTarget, true);
        action(branch->falseTarget, false);
    }
}

// The graph must have a valid entry and block targets.
inline std::vector<BlockId> reachableBlocks(const FunctionCFG& graph) {
    std::vector<BlockId> order{graph.entry};
    std::vector<bool> seen(graph.blocks.size());
    seen[graph.entry] = true;
    for (std::size_t i = 0; i < order.size(); ++i) {
        forEachTarget(graph.blocks[order[i]], [&](BlockId target, bool) {
            if (!seen[target]) {
                seen[target] = true;
                order.push_back(target);
            }
        });
    }
    return order;
}

}  // namespace fetor::detail
