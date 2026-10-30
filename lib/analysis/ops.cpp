#include "ops.h"

namespace fetor::detail {
namespace {

struct LowerExpression {
    const OpBuilder& ops;
    const ExpressionInfo& info;

    Op::Data operator()(const NameExpr& name) const {
        return LocalOp{std::get<ExpressionInfo::Variable>(info.category).id,
                       name.name};
    }
    Op::Data operator()(const LiteralExpr& literal) const {
        return LiteralOp{literal.spelling};
    }
    Op::Data operator()(const UnaryExpr& unary) const {
        return UnaryOp{unary.operation, ops.build(*unary.operand)};
    }
    Op::Data operator()(const ChainExpr& chain) const {
        ChainOp result{chain.operation,
                       ops.build(*chain.first),
                       ops.build(*chain.second),
                       {}};
        for (const auto& operand : chain.rest)
            result.rest.push_back(ops.build(*operand));
        return result;
    }
    Op::Data operator()(const AssignExpr& assignment) const {
        auto target = ops.build(*assignment.target);
        auto value = ops.build(*assignment.value);
        if (auto* local = std::get_if<LocalOp>(&target->data))
            return AssignOp{std::move(*local), std::move(value)};
        return AssignOp{std::move(std::get<IndexOp>(target->data)),
                        std::move(value)};
    }
    Op::Data operator()(const ApplyExpr& apply) const {
        std::vector<OpPtr> arguments;
        for (const auto& argument : apply.arguments)
            arguments.push_back(ops.build(*argument));
        if (std::holds_alternative<ExpressionInfo::Index>(info.category))
            return IndexOp{ops.build(*apply.base), std::move(arguments)};
        return CallOp{std::get<NameExpr>(apply.base->data).name,
                      std::move(arguments)};
    }
};

}  // namespace

OpPtr OpBuilder::build(const Declaration& declaration) const {
    DeclareOp result;
    const auto& bindings = declarations_.at(&declaration);
    for (std::size_t i = 0; i < declaration.names.size(); ++i)
        result.variables.push_back({bindings.at(i), declaration.names[i]});
    return std::make_unique<Op>(declaration.location, declaration.type,
                                std::move(result));
}

OpPtr OpBuilder::build(const Expression& expression) const {
    const auto& info = types_.at(&expression);
    return std::make_unique<Op>(
        expression.location, info.type,
        std::visit(LowerExpression{*this, info}, expression.data));
}

}  // namespace fetor::detail
