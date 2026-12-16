#include "fetor/cfg.h"

namespace fetor {
namespace {

struct CallCollector {
    const std::string& caller;
    CallGraph& graph;
    const std::map<Type, const ClassLayout*>& classes;

    void add(const std::string& callee) const {
        graph.functions.insert(callee);
        graph.edges.emplace(caller, callee);
    }

    void call(const CallOp& operation) const {
        add(operation.function);
        const auto* target = std::get_if<CallOp::Virtual>(&operation.dispatch);
        if (!target) return;
        const auto& receiver = target->receiver().type;
        for (const auto& [name, type] : classes) {
            auto* ancestor = type;
            while (ancestor->type != receiver && ancestor->parent)
                ancestor = classes.at(*ancestor->parent);
            if (ancestor->type == receiver)
                add(type->methods.at(target->slot())->name);
        }
    }

    void operator()(const Op& operation) const {
        if (const auto* function = std::get_if<CallOp>(&operation.data))
            call(*function);
        if (const auto* object = std::get_if<ObjectOp>(&operation.data))
            add(object->constructor);
        forEachOperand(operation, [&](const Op& operand) { (*this)(operand); });
    }
    void operator()(const OpPtr& operation) const { (*this)(*operation); }
    void operator()(const Execute& execution) const {
        std::visit(*this, execution.statement);
    }
    void operator()(const Branch& branch) const { (*this)(branch.condition); }
    void operator()(const Return& result) const { (*this)(result.value); }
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
    std::map<Type, const ClassLayout*> classes;
    for (const auto& type : analysis.classes) classes.emplace(type.type, &type);
    for (const auto& member : analysis.memberFunctions) {
        const auto& function = *member.signature;
        result.functions.insert(function.name);
        result.displayNames.emplace(function.name, function.displayName);
    }
    for (const auto& function : analysis.functions) {
        const CallCollector collect{function.function->name, result, classes};
        for (const auto& block : function.blocks)
            std::visit(collect, block.terminator);
    }
    return result;
}

}  // namespace fetor
