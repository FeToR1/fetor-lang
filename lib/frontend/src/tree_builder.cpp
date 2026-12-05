#include "tree_builder.h"

#include <algorithm>
#include <stdexcept>
#include <utility>

#include "fetor/integer.h"
#include "fetor/parse.h"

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

ExprPtr makeExpression(antlr4::Token* token, Expression::Data data) {
    return std::make_unique<Expression>(locationOf(token), std::move(data));
}

UnaryOperator unaryOperatorOf(const antlr4::Token* token) {
    switch (token->getType()) {
        case Parser::PLUS:
            return UnaryOperator::Positive;
        case Parser::MINUS:
            return UnaryOperator::Negative;
        case Parser::NOT:
            return UnaryOperator::Not;
        case Parser::BIT_NOT:
            return UnaryOperator::BitNot;
        default:
            throw std::logic_error("Unexpected operator token");
    }
}

BinaryOperator binaryOperatorOf(const antlr4::Token* token) {
    switch (token->getType()) {
        case Parser::OR:
            return BinaryOperator::Or;
        case Parser::AND:
            return BinaryOperator::And;
        case Parser::BIT_OR:
            return BinaryOperator::BitOr;
        case Parser::BIT_XOR:
            return BinaryOperator::BitXor;
        case Parser::BIT_AND:
            return BinaryOperator::BitAnd;
        case Parser::EQ:
            return BinaryOperator::Equal;
        case Parser::NEQ:
            return BinaryOperator::NotEqual;
        case Parser::LT:
            return BinaryOperator::Less;
        case Parser::LE:
            return BinaryOperator::LessEqual;
        case Parser::GT:
            return BinaryOperator::Greater;
        case Parser::GE:
            return BinaryOperator::GreaterEqual;
        case Parser::SHIFT_LEFT:
            return BinaryOperator::ShiftLeft;
        case Parser::SHIFT_RIGHT:
            return BinaryOperator::ShiftRight;
        case Parser::PLUS:
            return BinaryOperator::Add;
        case Parser::MINUS:
            return BinaryOperator::Subtract;
        case Parser::MULT:
            return BinaryOperator::Multiply;
        case Parser::DIV:
            return BinaryOperator::Divide;
        case Parser::FLOOR_DIV:
            return BinaryOperator::FloorDivide;
        case Parser::MOD:
            return BinaryOperator::Modulo;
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
            return TypeKind::Int;
        case Parser::DEC_LIT:
        case Parser::HEX_LIT:
        case Parser::BITS_LIT:
            try {
                return parseInteger(token->getText()).type;
            } catch (const std::invalid_argument& error) {
                const auto location = locationOf(token);
                throw ParseError{location.line, location.column, error.what()};
            }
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
    std::vector<std::size_t> ranks;
    while (auto* array = dynamic_cast<Parser::ArrayTypeContext*>(context)) {
        std::size_t rank = 1;
        for (auto* child : array->children)
            if (child->getText() == ",") ++rank;
        ranks.push_back(rank);
        context = array->typeRef();
    }
    Type result = dynamic_cast<Parser::BuiltinTypeRefContext*>(context)
                      ? Type{typeKindOf(context->getStart())}
                      : Type{context->getText()};
    if (result == Type{"InputLine"}) result = Type{TypeKind::InputLine};
    if (result == Type{"PrintArg"}) result = Type{TypeKind::PrintArg};
    result.arrayRanks.assign(ranks.rbegin(), ranks.rend());
    return result;
}

ExprPtr buildExpression(Context* context) {
    if (auto* primary = dynamic_cast<Parser::PrimaryExprContext*>(context)) {
        if (primary->expr()) return buildExpression(primary->expr());
        auto* token = primary->getStart();
        if (primary->IDENTIFIER())
            return makeExpression(token, NameExpr{token->getText()});
        return makeExpression(token,
                              LiteralExpr{typeKindOf(token), token->getText()});
    }
    if (auto* unary = dynamic_cast<Parser::UnaryExprContext*>(context);
        unary && unary->unaryExpr())
        return makeExpression(unary->getStart(),
                              UnaryExpr{unaryOperatorOf(unary->getStart()),
                                        buildExpression(unary->unaryExpr())});
    if (auto* call = dynamic_cast<Parser::PostfixExprContext*>(context);
        call && call->postfixExpr()) {
        ApplyExpr apply{buildExpression(call->postfixExpr()), {}};
        if (call->exprList())
            for (auto* argument : call->exprList()->expr())
                apply.arguments.push_back(buildExpression(argument));
        return makeExpression(call->getStart(), std::move(apply));
    }

    // Binary rules alternate operands/operators; assignment recurses on the
    // right.
    auto result =
        buildExpression(static_cast<Context*>(context->children.front()));
    for (std::size_t i = 1; i < context->children.size(); i += 2) {
        auto* token =
            static_cast<antlr4::tree::TerminalNode*>(context->children[i])
                ->getSymbol();
        auto right =
            buildExpression(static_cast<Context*>(context->children[i + 1]));
        if (token->getType() == Parser::ASSIGN) {
            result = makeExpression(
                token, AssignExpr{std::move(result), std::move(right)});
        } else {
            const auto kind = binaryOperatorOf(token);
            if (auto* chain = std::get_if<ChainExpr>(&result->data);
                chain && chain->operation == kind)
                chain->rest.push_back(std::move(right));
            else
                result = makeExpression(
                    token,
                    ChainExpr{kind, std::move(result), std::move(right), {}});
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
        auto* current = result.get();
        const auto conditions = branch->expr();
        const auto bodies = branch->block();
        // Each elif is an ordinary if inside the preceding else.
        for (std::size_t i = 0; i < conditions.size(); ++i) {
            if (i != 0) {
                auto next = std::make_unique<If>(
                    locationOf(branch->ELIF(i - 1)->getSymbol()));
                current->elseBody.emplace(next->location);
                auto* nested = next.get();
                current->elseBody->statements.push_back(std::move(next));
                current = nested;
            }
            current->condition = buildExpression(conditions[i]);
            current->thenBody = buildBlock(bodies[i]);
        }
        if (branch->ELSE()) current->elseBody = buildBlock(bodies.back());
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
            std::optional<LiteralExpr> defaultValue;
            if (auto* literal = parameter->literal())
                defaultValue = LiteralExpr{typeKindOf(literal->getStart()),
                                           literal->getText()};
            result->parameters.push_back({parameter->IDENTIFIER()->getText(),
                                          buildType(parameter->typeRef()),
                                          locationOf(parameter->getStart()),
                                          std::move(defaultValue)});
        }
    }
    if (context->DECLARE()) {
        const auto unquote = [](auto* token) {
            const auto text = token->getSymbol()->getText();
            return text.substr(1, text.size() - 2);
        };
        result->external = ExternalFunction{
            unquote(context->STRING_LIT(0)),
            context->ALIAS() ? unquote(context->STRING_LIT(1)) : result->name};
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
