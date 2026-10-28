#include "ops.h"

namespace fetor::detail {
namespace {

class LocalCollector : public Visitor {
   public:
    std::set<std::string> names;

    void visit(const Function& function) override {
        for (const auto& parameter : function.parameters)
            names.insert(parameter.name);
        if (function.body) function.body->accept(*this);
    }
    void visit(const Block& block) override {
        for (const auto& statement : block.statements) statement->accept(*this);
    }
    void visit(const Declaration& declaration) override {
        names.insert(declaration.names.begin(), declaration.names.end());
    }
    void visit(const If& branch) override {
        branch.thenBody.accept(*this);
        if (branch.elseBody.has_value()) branch.elseBody->accept(*this);
    }
    void visit(const Loop& loop) override { loop.body.accept(*this); }
    void visit(const Program&) override {}
    void visit(const Break&) override {}
    void visit(const Result&) override {}
    void visit(const Expression&) override {}
};

}  // namespace

OpBuilder::OpBuilder(const Function& function) {
    LocalCollector collector;
    function.accept(collector);
    locals_ = std::move(collector.names);
}

std::unique_ptr<Op> OpBuilder::build(const Declaration& declaration) const {
    auto result = std::make_unique<Op>(OpKind::Declare, declaration.location);
    result->type = declaration.type;
    for (const auto& name : declaration.names)
        result->operands.push_back(
            std::make_unique<Op>(OpKind::Name, declaration.location, name));
    return result;
}

std::unique_ptr<Op> OpBuilder::build(const Expression& expression) const {
    OpKind kind;
    switch (expression.kind) {
        case ExpressionKind::Name: kind = OpKind::Name; break;
        case ExpressionKind::Literal: kind = OpKind::Literal; break;
        case ExpressionKind::Unary: kind = OpKind::Unary; break;
        case ExpressionKind::Binary: kind = OpKind::Binary; break;
        case ExpressionKind::CallOrIndex: {
            const auto& callee = *expression.operands.front();
            const bool local = callee.kind == ExpressionKind::Name &&
                               locals_.count(callee.value) != 0;
            kind = local ? OpKind::Index : OpKind::Call;
            break;
        }
    }
    auto result = std::make_unique<Op>(kind, expression.location, expression.value,
                                      expression.operatorKind);
    for (const auto& operand : expression.operands)
        result->operands.push_back(build(*operand));
    return result;
}

}  // namespace fetor::detail
