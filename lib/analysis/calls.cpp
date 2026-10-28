#include "fetor/cfg.h"

namespace fetor {
namespace {

void collectCalls(const Op& operation, const std::string& caller, CallGraph& graph) {
    if (operation.kind == OpKind::Call) {
        const auto& callee = *operation.operands.front();
        if (callee.kind == OpKind::Name) {
            graph.functions.insert(callee.value);
            graph.edges.emplace(caller, callee.value);
        }
    }
    for (const auto& operand : operation.operands)
        collectCalls(*operand, caller, graph);
}

}  // namespace

CallGraph buildCallGraph(const AnalysisResult& analysis) {
    CallGraph result;
    for (const auto& file : analysis.files) {
        if (!file.tree) continue;
        for (const auto& function : file.tree->functions)
            result.functions.insert(function->name);
    }
    for (const auto& function : analysis.functions) {
        for (const auto& block : function.blocks) {
            if (const auto* computation = std::get_if<Computation>(&block.terminator))
                collectCalls(*computation->operation, function.function->name, result);
            else if (const auto* branch = std::get_if<Branch>(&block.terminator))
                collectCalls(*branch->condition, function.function->name, result);
            else if (const auto* returned = std::get_if<Return>(&block.terminator))
                collectCalls(*returned->value, function.function->name, result);
        }
    }
    return result;
}

}  // namespace fetor
