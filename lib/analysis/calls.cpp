#include "fetor/cfg.h"

namespace fetor {
namespace {

void collectCalls(const Op& operation, const std::string& caller,
                  CallGraph& graph) {
    if (const auto* call = std::get_if<CallOp>(&operation.data)) {
        graph.functions.insert(call->function);
        graph.edges.emplace(caller, call->function);
    }
    forEachOperand(operation, [&](const Op& operand) {
        collectCalls(operand, caller, graph);
    });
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
            if (const auto* statement =
                    std::get_if<Execute>(&block.terminator)) {
                if (const auto* operation =
                        std::get_if<OpPtr>(&statement->statement))
                    collectCalls(**operation, function.function->name, result);
            } else if (const auto* branch =
                           std::get_if<Branch>(&block.terminator))
                collectCalls(*branch->condition, function.function->name,
                             result);
            else if (const auto* returned =
                         std::get_if<Return>(&block.terminator))
                collectCalls(*returned->value, function.function->name, result);
        }
    }
    return result;
}

}  // namespace fetor
