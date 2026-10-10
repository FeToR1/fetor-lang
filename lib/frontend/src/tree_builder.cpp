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

Type buildType(Parser::TypeRefContext* context) {
    Type result;
    while (auto* array = dynamic_cast<Parser::ArrayTypeContext*>(context)) {
        std::size_t rank = 1;
        for (auto* child : array->children)
            if (child->getText() == ",") ++rank;
        result.ranks.push_back(rank);
        context = array->typeRef();
    }
    result.name = context->getText();
    std::reverse(result.ranks.begin(), result.ranks.end());
    return result;
}

std::optional<Type> optionalType(Parser::TypeRefContext* context) {
    return context ? std::optional<Type>(buildType(context)) : std::nullopt;
}

ExprPtr buildExpression(Context* context) {
    if (auto* primary = dynamic_cast<Parser::PrimaryExprContext*>(context)) {
        if (primary->expr()) return buildExpression(primary->expr());
        return makeExpression(primary->IDENTIFIER() ? ExpressionKind::Name
                                                    : ExpressionKind::Literal,
                              primary->getStart(), primary->getText());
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

    // All precedence levels have the same shape: operand (operator operand)*.
    auto result =
        buildExpression(static_cast<Context*>(context->children.front()));
    for (std::size_t index = 1; index < context->children.size(); index += 2) {
        auto* token =
            static_cast<antlr4::tree::TerminalNode*>(context->children[index])
                ->getSymbol();
        auto right = buildExpression(
            static_cast<Context*>(context->children[index + 1]));
        const auto kind = operatorOf(token);
        if (result->kind == ExpressionKind::Binary &&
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

Block buildBlock(const std::vector<Parser::StatementContext*>& statements,
                 antlr4::Token* start) {
    Block result(locationOf(start));
    for (auto* statement : statements)
        result.statements.push_back(buildStatement(statement));
    return result;
}

std::unique_ptr<Node> buildStatement(Parser::StatementContext* context) {
    if (auto* expression = context->expressionStatement())
        return buildExpression(expression->expr());
    if (auto* declaration = context->varStatement()) {
        auto result = makeNode<Declaration>(declaration);
        result->type = buildType(declaration->typeRef());
        if (declaration->identifierList()) {
            for (auto* identifier : declaration->identifierList()->IDENTIFIER())
                result->names.push_back(identifier->getText());
        }
        return result;
    }
    if (auto* branch = context->ifStatement()) {
        auto result = makeNode<If>(branch);
        result->condition = buildExpression(branch->expr());
        result->thenBody = Block(locationOf(branch->THEN()->getSymbol()));
        if (branch->ELSE())
            result->elseBody.emplace(locationOf(branch->ELSE()->getSymbol()));
        for (auto* statement : branch->statement()) {
            const bool inElse =
                branch->ELSE() &&
                statement->getStart()->getTokenIndex() >
                    branch->ELSE()->getSymbol()->getTokenIndex();
            auto& body = inElse ? *result->elseBody : result->thenBody;
            body.statements.push_back(buildStatement(statement));
        }
        return result;
    }
    if (auto* loop = context->whileStatement()) {
        auto result = makeNode<Loop>(loop);
        result->condition = buildExpression(loop->expr());
        result->body = buildBlock(loop->statement(), loop->getStart());
        return result;
    }
    if (auto* loop = context->doStatement()) {
        auto result = makeNode<Loop>(loop);
        result->kind = loop->UNTIL() ? LoopKind::DoUntil : LoopKind::DoWhile;
        result->condition = buildExpression(loop->expr());
        result->body = buildBlock(loop->statement(), loop->getStart());
        return result;
    }
    return makeNode<Break>(context->breakStatement());
}

std::unique_ptr<Function> buildFunction(Parser::SourceItemContext* context) {
    auto result = makeNode<Function>(context);
    auto* signature = context->funcSignature();
    result->name = signature->IDENTIFIER()->getText();
    result->returnType = optionalType(signature->typeRef());
    if (signature->argList()) {
        for (auto* parameter : signature->argList()->argDef()) {
            result->parameters.push_back({parameter->IDENTIFIER()->getText(),
                                          optionalType(parameter->typeRef()),
                                          locationOf(parameter->getStart())});
        }
    }
    if (auto* body = context->functionBody()) {
        result->body = std::make_unique<Block>(
            buildBlock(body->statement(), body->getStart()));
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
