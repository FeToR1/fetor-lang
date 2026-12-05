#include "ops.h"

namespace fetor::detail {
namespace {

OpPtr convert(OpPtr value, const Type& type) {
    if (value->type == type) return value;
    const auto location = value->location;
    return std::make_unique<Op>(location, type, ConvertOp{std::move(value)});
}

OpPtr buildChain(const OpBuilder& ops, const ChainExpr& chain,
                 SourceLocation location) {
    auto value = ops.build(*chain.first);
    chain.forEachTail([&](const Expression& expression) {
        auto right = ops.build(expression);
        auto type = value->type;
        if (type.isIntegerScalar() && right->type.isIntegerScalar()) {
            const bool shift = chain.operation == BinaryOperator::ShiftLeft ||
                               chain.operation == BinaryOperator::ShiftRight;
            type = shift ? promotedInteger(type)
                         : commonInteger(type, right->type);
            const auto rightType = shift ? promotedInteger(right->type) : type;
            value = convert(std::move(value), type);
            right = convert(std::move(right), rightType);
        }
        if (isComparison(chain.operation)) type = Type{TypeKind::Bool};
        if (auto* flat = std::get_if<ChainOp>(&value->data);
            flat && flat->operation == chain.operation && value->type == type &&
            !isComparison(chain.operation)) {
            flat->rest.push_back(std::move(right));
        } else {
            value = std::make_unique<Op>(
                location, type,
                ChainOp{
                    chain.operation, std::move(value), std::move(right), {}});
        }
    });
    return value;
}

struct LowerExpression {
    const OpBuilder& ops;
    const ExpressionInfo& info;
    SourceLocation location;

    Op::Data operator()(const NameExpr& name) const {
        return LocalBinding{
            std::get<ExpressionInfo::Variable>(info.category).id, name.name};
    }
    Op::Data operator()(const LiteralExpr& literal) const {
        return LiteralOp{literal.spelling};
    }
    Op::Data operator()(const UnaryExpr& unary) const {
        auto operand = ops.build(*unary.operand);
        if (operand->type.isIntegerScalar())
            operand = convert(std::move(operand), info.type);
        return UnaryOp{unary.operation, std::move(operand)};
    }
    Op::Data operator()(const ChainExpr& chain) const {
        return std::move(buildChain(ops, chain, location)->data);
    }
    Op::Data operator()(const AssignExpr& assignment) const {
        auto target = ops.build(*assignment.target);
        auto value = ops.build(*assignment.value);
        if (auto* local = std::get_if<LocalBinding>(&target->data))
            return AssignOp{std::move(*local), std::move(value)};
        return AssignOp{std::move(std::get<IndexOp>(target->data)),
                        std::move(value)};
    }
    Op::Data operator()(const ApplyExpr& apply) const {
        std::vector<OpPtr> arguments;
        for (const auto& argument : apply.arguments)
            arguments.push_back(ops.build(*argument));
        if (std::holds_alternative<ExpressionInfo::ArrayCreation>(
                info.category))
            return ArrayOp{std::move(arguments)};
        if (std::holds_alternative<ExpressionInfo::Index>(info.category))
            return IndexOp{ops.build(*apply.base), std::move(arguments)};
        const auto& function =
            *std::get<ExpressionInfo::Call>(info.category).signature;
        for (auto i = arguments.size(); i < function.parameters.size(); ++i) {
            const auto& parameter = function.parameters[i];
            const auto& literal = *parameter.defaultValue;
            arguments.push_back(
                convert(std::make_unique<Op>(location, Type{literal.type},
                                             LiteralOp{literal.spelling}),
                        parameter.type));
        }
        return CallOp{function.name, std::move(arguments)};
    }
};

}  // namespace

OpPtr OpBuilder::build(const Expression& expression) const {
    const auto& info = types_.expressions.at(&expression);
    auto result = std::make_unique<Op>(
        expression.location,
        std::holds_alternative<ExpressionInfo::Call>(info.category)
            ? std::get<ExpressionInfo::Call>(info.category)
                  .signature->returnType
            : info.type,
        std::visit(LowerExpression{*this, info, expression.location},
                   expression.data));
    if (const auto conversion = types_.conversions.find(&expression);
        conversion != types_.conversions.end())
        result = convert(std::move(result), conversion->second);
    return result;
}

}  // namespace fetor::detail
