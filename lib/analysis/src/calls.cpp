#include "fetor/cfg.h"

namespace fetor {
namespace {

struct CallCollector {
    const std::string& caller;
    CallGraph& graph;

    void operator()(const Op& operation) const {
        if (const auto* call = std::get_if<CallOp>(&operation.data)) {
            graph.functions.insert(call->function);
            graph.edges.emplace(caller, call->function);
        }
        forEachOperand(operation, [&](const Op& operand) { (*this)(operand); });
    }
    void operator()(const OpPtr& operation) const { (*this)(*operation); }
    void operator()(const Execute& execution) const {
        std::visit(*this, execution.statement);
    }
    void operator()(const Branch& branch) const { (*this)(branch.condition); }
    void operator()(const Return& result) const { (*this)(result.value); }
    void operator()(const PrintValue& print) const {
        (*this)(print.value);
        if (print.newline) (*this)(print.newline);
    }
    void operator()(const LocalDeclaration&) const {}
    void operator()(const Exit&) const {}
    void operator()(const Jump&) const {}
};

}  // namespace

CallGraph buildCallGraph(const AnalysisResult& analysis) {
    CallGraph result;
    for (const auto& file : analysis.files) {
        if (!file.tree) continue;
        for (const auto& function : file.tree->functions)
            result.functions.insert(function->name);
    }
    for (const auto& function : analysis.functions) {
        const CallCollector collect{function.function->name, result};
        for (const auto& block : function.blocks)
            std::visit(collect, block.terminator);
    }
    return result;
}

}  // namespace fetor
