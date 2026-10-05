#include "fetor/cfg.h"

namespace fetor {
namespace {

class CallCollector : public Visitor {
   public:
    CallCollector(CallGraph& graph, const std::string& caller)
        : graph_(graph), caller_(caller) {}

    void collect(const FunctionCFG& function) {
        // Gather all function-local names, including unreachable declarations.
        function.function->accept(*this);
        declarationsOnly_ = false;
        for (const auto& block : function.blocks) {
            for (const auto* operation : block.operations)
                operation->accept(*this);
            if (const auto* branch = std::get_if<Branch>(&block.terminator))
                branch->condition->accept(*this);
        }
    }

    void visit(const Function& function) override {
        for (const auto& parameter : function.parameters)
            locals_.insert(parameter.name);
        if (function.body) function.body->accept(*this);
    }

    void visit(const Block& block) override {
        for (const auto& statement : block.statements) statement->accept(*this);
    }

    void visit(const If& branch) override {
        branch.thenBody.accept(*this);
        if (branch.elseBody.has_value()) branch.elseBody->accept(*this);
    }

    void visit(const Loop& loop) override { loop.body.accept(*this); }

    void visit(const Declaration& declaration) override {
        locals_.insert(declaration.names.begin(), declaration.names.end());
    }

    void visit(const Expression& expression) override {
        if (declarationsOnly_) return;
        if (expression.kind == ExpressionKind::CallOrIndex) {
            const auto& callee = *expression.operands.front();
            if (callee.kind == ExpressionKind::Name &&
                locals_.count(callee.value) == 0) {
                graph_.functions.insert(callee.value);
                graph_.edges.emplace(caller_, callee.value);
            }
        }
        for (const auto& operand : expression.operands) operand->accept(*this);
    }

    void visit(const Program&) override {}
    void visit(const Break&) override {}

   private:
    CallGraph& graph_;
    const std::string& caller_;
    std::set<std::string> locals_;
    bool declarationsOnly_ = true;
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
        CallCollector collector(result, function.function->name);
        collector.collect(function);
    }
    return result;
}

}  // namespace fetor
