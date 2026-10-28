#include "tree_builder.h"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace fetor::detail {
namespace {
using Parser = FETORParser;
using Context = antlr4::ParserRuleContext;
using ExprPtr = std::unique_ptr<Expression>;

SourceLocation locationOf(const antlr4::Token* token) {
    return token ? SourceLocation{token->getLine(),
                                  token->getCharPositionInLine()}
                 : SourceLocation{};
}

template <typename T>
std::unique_ptr<T> makeNode(Context* context) {
    return std::make_unique<T>(locationOf(context->getStart()));
}

ExprPtr makeExpression(ExpressionKind kind, antlr4::Token* token,
                       std::string value = {},
                       Operator operatorKind = Operator::None) {
    return std::make_unique<Expression>(kind, std::move(value),
                                        locationOf(token), operatorKind);
}

Operator operatorOf(const antlr4::Token* token, bool unary = false) {
    switch (token->getType()) {
        case Parser::PLUS:
            return unary ? Operator::Positive : Operator::Add;
        case Parser::MINUS:
            return unary ? Operator::Negative : Operator::Subtract;
        case Parser::NOT:
            return Operator::Not;
        case Parser::BIT_NOT:
            return Operator::BitNot;
        case Parser::ASSIGN:
            return Operator::Assign;
        case Parser::OR:
            return Operator::Or;
        case Parser::AND:
            return Operator::And;
        case Parser::BIT_OR:
            return Operator::BitOr;
        case Parser::BIT_XOR:
            return Operator::BitXor;
        case Parser::BIT_AND:
            return Operator::BitAnd;
        case Parser::EQ:
            return Operator::Equal;
        case Parser::NEQ:
            return Operator::NotEqual;
        case Parser::LT:
            return Operator::Less;
        case Parser::LE:
            return Operator::LessEqual;
        case Parser::GT:
            return Operator::Greater;
        case Parser::GE:
            return Operator::GreaterEqual;
        case Parser::SHIFT_LEFT:
            return Operator::ShiftLeft;
        case Parser::SHIFT_RIGHT:
            return Operator::ShiftRight;
        case Parser::MULT:
            return Operator::Multiply;
        case Parser::DIV:
            return Operator::Divide;
        case Parser::FLOOR_DIV:
            return Operator::FloorDivide;
        case Parser::MOD:
            return Operator::Modulo;
        default:
            throw std::logic_error("Unexpected operator token");
    }
}

TypeKind typeKindOf(const antlr4::Token* token) {
    switch (token->getType()) {
        case Parser::BOOL:
        case Parser::BOOL_LIT:
            return TypeKind::Bool;
        case Parser::BYTE:
            return TypeKind::Byte;
        case Parser::INT:
        case Parser::DEC_LIT:
        case Parser::HEX_LIT:
        case Parser::BITS_LIT:
            return TypeKind::Int;
        case Parser::UINT:
            return TypeKind::UInt;
        case Parser::LONG:
            return TypeKind::Long;
        case Parser::ULONG:
            return TypeKind::ULong;
        case Parser::CHAR:
        case Parser::CHAR_LIT:
            return TypeKind::Char;
        case Parser::STRING:
        case Parser::STRING_LIT:
            return TypeKind::String;
        default:
            throw std::logic_error("Unexpected type or literal token");
    }
}

Type buildType(Parser::TypeRefContext* context) {
    Type result;
    while (auto* array = dynamic_cast<Parser::ArrayTypeContext*>(context)) {
        std::size_t rank = 1;
        for (auto* child : array->children)
            if (child->getText() == ",") ++rank;
        result.arrayRanks.push_back(rank);
        context = array->typeRef();
    }
    if (dynamic_cast<Parser::BuiltinTypeRefContext*>(context))
        result.kind = typeKindOf(context->getStart());
    else {
        result.kind = TypeKind::Custom;
        result.customName = context->getText();
    }
    std::reverse(result.arrayRanks.begin(), result.arrayRanks.end());
    return result;
}

ExprPtr buildExpression(Context* context) {
    if (auto* primary = dynamic_cast<Parser::PrimaryExprContext*>(context)) {
        if (primary->expr()) return buildExpression(primary->expr());
        auto result =
            makeExpression(primary->IDENTIFIER() ? ExpressionKind::Name
                                                 : ExpressionKind::Literal,
                           primary->getStart(), primary->getText());
        if (primary->literal())
            result->literalTypeKind = typeKindOf(primary->getStart());
        return result;
    }
    if (auto* unary = dynamic_cast<Parser::UnaryExprContext*>(context);
        unary && unary->unaryExpr()) {
        auto result = makeExpression(ExpressionKind::Unary, unary->getStart(),
                                     unary->getStart()->getText(),
                                     operatorOf(unary->getStart(), true));
        result->operands.push_back(buildExpression(unary->unaryExpr()));
        return result;
    }
    if (auto* call = dynamic_cast<Parser::PostfixExprContext*>(context);
        call && call->postfixExpr()) {
        auto result =
            makeExpression(ExpressionKind::CallOrIndex, call->getStart());
        result->operands.push_back(buildExpression(call->postfixExpr()));
        if (call->exprList()) {
            for (auto* argument : call->exprList()->expr())
                result->operands.push_back(buildExpression(argument));
        }
        return result;
    }

    // Binary rules alternate operands/operators; assignment recurses on the right.
    auto result =
        buildExpression(static_cast<Context*>(context->children.front()));
    for (std::size_t index = 1; index < context->children.size(); index += 2) {
        auto* token =
            static_cast<antlr4::tree::TerminalNode*>(context->children[index])
                ->getSymbol();
        auto right = buildExpression(
            static_cast<Context*>(context->children[index + 1]));
        const auto kind = operatorOf(token);
        if (kind != Operator::Assign && result->kind == ExpressionKind::Binary &&
            result->operatorKind == kind) {
            result->operands.push_back(std::move(right));
        } else {
            auto operation = makeExpression(ExpressionKind::Binary, token,
                                            token->getText(), kind);
            operation->operands.push_back(std::move(result));
            operation->operands.push_back(std::move(right));
            result = std::move(operation);
        }
    }
    return result;
}

std::unique_ptr<Node> buildStatement(Parser::StatementContext* context);

Block buildBlock(Parser::BlockContext* context) {
    Block result(locationOf(context->getStart()));
    for (auto* statement : context->statement())
        result.statements.push_back(buildStatement(statement));
    if (auto* expression = context->resultExpression()) {
        auto value = makeNode<Result>(expression);
        value->value = buildExpression(expression->expr());
        result.statements.push_back(std::move(value));
    }
    return result;
}

std::unique_ptr<Node> buildStatement(Parser::StatementContext* context) {
    if (auto* expression = context->expressionStatement())
        return buildExpression(expression->expr());
    if (auto* declaration = context->varStatement()) {
        auto result = makeNode<Declaration>(declaration);
        result->type = buildType(declaration->typeRef());
        for (auto* identifier : declaration->identifierList()->IDENTIFIER())
            result->names.push_back(identifier->getText());
        return result;
    }
    if (auto* branch = context->ifStatement()) {
        auto result = makeNode<If>(branch);
        result->condition = buildExpression(branch->expr());
        result->thenBody = buildBlock(branch->block(0));
        if (branch->ELSE())
            result->elseBody = buildBlock(branch->block(1));
        return result;
    }
    if (auto* loop = context->whileStatement()) {
        auto result = makeNode<Loop>(loop);
        result->condition = buildExpression(loop->expr());
        result->body = buildBlock(loop->block());
        return result;
    }
    if (auto* loop = context->doStatement()) {
        auto result = makeNode<Loop>(loop);
        result->kind = loop->UNTIL() ? LoopKind::DoUntil : LoopKind::DoWhile;
        result->condition = buildExpression(loop->expr());
        result->body = buildBlock(loop->block());
        return result;
    }
    return makeNode<Break>(context->breakStatement());
}

std::unique_ptr<Function> buildFunction(Parser::SourceItemContext* context) {
    auto result = makeNode<Function>(context);
    auto* signature = context->funcSignature();
    result->name = signature->IDENTIFIER()->getText();
    result->returnType = buildType(signature->typeRef());
    if (signature->argList()) {
        for (auto* parameter : signature->argList()->argDef()) {
            result->parameters.push_back({parameter->IDENTIFIER()->getText(),
                                          buildType(parameter->typeRef()),
                                          locationOf(parameter->getStart())});
        }
    }
    if (auto* body = context->functionBody()) {
        result->body = std::make_unique<Block>(buildBlock(body->block()));
    }
    return result;
}

}  // namespace

std::unique_ptr<Program> buildTree(Parser::ProgramContext* program) {
    auto result = makeNode<Program>(program);
    for (auto* function : program->sourceItem())
        result->functions.push_back(buildFunction(function));
    return result;
}

}  // namespace fetor::detail
