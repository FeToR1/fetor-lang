#include "ops.h"

namespace fetor::detail {

std::unique_ptr<Op> OpBuilder::build(const Declaration& declaration) const {
    auto result = std::make_unique<Op>(OpKind::Declare, declaration.location);
    result->type = declaration.type;
    for (const auto& name : declaration.names) {
        auto variable = std::make_unique<Op>(OpKind::Name, declaration.location, name);
        variable->type = declaration.type;
        result->operands.push_back(std::move(variable));
    }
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
            kind = types_.at(&expression).category == ExpressionInfo::Category::Index
                       ? OpKind::Index : OpKind::Call;
            break;
        }
    }
    auto result = std::make_unique<Op>(kind, expression.location, expression.value,
                                      expression.operatorKind);
    const auto type = types_.find(&expression);
    if (type != types_.end()) result->type = type->second.type;
    for (const auto& operand : expression.operands)
        result->operands.push_back(build(*operand));
    return result;
}

}  // namespace fetor::detail
