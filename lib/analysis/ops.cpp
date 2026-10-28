#include "ops.h"

namespace fetor::detail {

std::unique_ptr<Op> OpBuilder::build(const Declaration& declaration) const {
    auto result = std::make_unique<Op>(OpKind::Declare, declaration.location);
    result->type = declaration.type;
    const auto& bindings = declarations_.at(&declaration);
    for (std::size_t i = 0; i < declaration.names.size(); ++i) {
        const auto& name = declaration.names[i];
        auto variable = std::make_unique<Op>(OpKind::Name, declaration.location, name);
        variable->type = declaration.type;
        variable->localId = bindings.at(i);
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
    if (type != types_.end()) {
        result->type = type->second.type;
        result->localId = type->second.localId;
    }
    for (const auto& operand : expression.operands)
        result->operands.push_back(build(*operand));
    return result;
}

}  // namespace fetor::detail
