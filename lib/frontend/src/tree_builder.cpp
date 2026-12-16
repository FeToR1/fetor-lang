#include "tree_builder.h"

#include <algorithm>
#include <stdexcept>
#include <string_view>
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
            return TypeKind::Bool;
        case Parser::BYTE:
            return TypeKind::Byte;
        case Parser::INT:
            return TypeKind::Int;
        case Parser::UINT:
            return TypeKind::UInt;
        case Parser::LONG:
            return TypeKind::Long;
        case Parser::ULONG:
            return TypeKind::ULong;
        case Parser::CHAR:
            return TypeKind::Char;
        case Parser::STRING:
            return TypeKind::String;
        default:
            throw std::logic_error("Unexpected type or literal token");
    }
}

LiteralExpr buildLiteral(const antlr4::Token* token) {
    auto spelling = token->getText();
    const auto location = locationOf(token);
    switch (token->getType()) {
        case Parser::BOOL_LIT: {
            const bool value = spelling == "true";
            return {TypeKind::Bool, std::move(spelling), value};
        }
        case Parser::CHAR_LIT: {
            const auto bytes =
                std::string_view(spelling).substr(1, spelling.size() - 2);
            std::uint32_t value = static_cast<unsigned char>(bytes.front());
            if (bytes.size() > 1) {
                value &= (1u << (7 - bytes.size())) - 1;
                for (std::size_t i = 1; i < bytes.size(); ++i)
                    value = (value << 6) |
                            (static_cast<unsigned char>(bytes[i]) & 0x3f);
            }
            return {TypeKind::Char, std::move(spelling), value};
        }
        case Parser::STRING_LIT: {
            constexpr std::string_view escapes = "nrt0\\\"";
            constexpr std::string_view values{"\n\r\t\0\\\"", 6};
            std::string value;
            for (std::size_t i = 1; i + 1 < spelling.size(); ++i) {
                auto byte = spelling[i];
                if (byte == '\\') {
                    const auto escape = escapes.find(spelling[++i]);
                    if (escape == std::string_view::npos)
                        throw ParseError{location.line, location.column,
                                         "Unsupported string escape"};
                    byte = values[escape];
                }
                value.push_back(byte);
            }
            return {TypeKind::String, std::move(spelling), std::move(value)};
        }
        case Parser::DEC_LIT:
        case Parser::HEX_LIT:
        case Parser::BITS_LIT:
            try {
                const auto integer = parseInteger(spelling);
                return {integer.type, std::move(spelling), integer.value};
            } catch (const std::invalid_argument& error) {
                throw ParseError{location.line, location.column, error.what()};
            }
        default:
            throw std::logic_error("Expected a literal token");
    }
}

Type buildType(Parser::TypeRefContext* context);

Type buildNamedType(Parser::NamedTypeContext* context) {
    std::vector<Type> arguments;
    for (auto* argument : context->typeRef())
        arguments.push_back(buildType(argument));
    return Type{context->IDENTIFIER()->getText(), std::move(arguments)};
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
    Type result =
        dynamic_cast<Parser::BuiltinTypeRefContext*>(context)
            ? Type{typeKindOf(context->getStart())}
            : buildNamedType(static_cast<Parser::CustomTypeRefContext*>(context)
                                 ->namedType());
    std::reverse(ranks.begin(), ranks.end());
    return result.withOuterArrays(ranks);
}

ExprPtr buildExpression(Context* context);

Arguments buildArguments(Parser::ExprListContext* context) {
    Arguments result;
    if (context)
        for (auto* expression : context->expr())
            result.push_back(buildExpression(expression));
    return result;
}

ExprPtr buildExpression(Context* context) {
    if (auto* primary = dynamic_cast<Parser::PrimaryExprContext*>(context)) {
        if (primary->expr()) return buildExpression(primary->expr());
        auto* token = primary->getStart();
        if (primary->NEW()) {
            NewExpr creation{{}, buildArguments(primary->exprList())};
            if (auto* type = primary->namedType())
                creation.type = buildNamedType(type);
            return makeExpression(token, std::move(creation));
        }
        if (primary->IDENTIFIER() || primary->SELF())
            return makeExpression(token, NameExpr{token->getText()});
        return makeExpression(token, buildLiteral(token));
    }
    if (auto* unary = dynamic_cast<Parser::UnaryExprContext*>(context);
        unary && unary->unaryExpr())
        return makeExpression(unary->getStart(),
                              UnaryExpr{unaryOperatorOf(unary->getStart()),
                                        buildExpression(unary->unaryExpr())});
    if (auto* call = dynamic_cast<Parser::PostfixExprContext*>(context);
        call && call->typeRef()) {
        auto* name = call->IDENTIFIER()->getSymbol();
        return makeExpression(
            name, ApplyExpr{makeExpression(name, NameExpr{name->getText()}),
                            buildArguments(call->exprList()),
                            buildType(call->typeRef())});
    } else if (call && call->postfixExpr()) {
        auto base = buildExpression(call->postfixExpr());
        if (call->DOT())
            return makeExpression(
                call->DOT()->getSymbol(),
                MemberExpr{std::move(base), call->IDENTIFIER()->getText()});
        return makeExpression(
            call->getStart(),
            ApplyExpr{std::move(base), buildArguments(call->exprList()), {}});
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
        result.statements.push_back(
            std::make_unique<Result>(locationOf(expression->getStart()),
                                     buildExpression(expression->expr())));
    }
    return result;
}

std::unique_ptr<Node> buildStatement(Parser::StatementContext* context) {
    if (auto* expression = context->expressionStatement())
        return buildExpression(expression->expr());
    if (auto* declaration = context->variableDecl()) {
        std::vector<std::string> names;
        for (auto* identifier : declaration->identifierList()->IDENTIFIER())
            names.push_back(identifier->getText());
        return std::make_unique<Declaration>(
            locationOf(declaration->getStart()), std::move(names),
            buildType(declaration->typeRef()));
    }
    if (auto* branch = context->ifStatement()) {
        const auto conditions = branch->expr();
        const auto bodies = branch->block();
        std::vector<ExprPtr> expressions;
        std::vector<Block> blocks;
        for (std::size_t i = 0; i < conditions.size(); ++i) {
            expressions.push_back(buildExpression(conditions[i]));
            blocks.push_back(buildBlock(bodies[i]));
        }
        std::optional<Block> otherwise;
        if (branch->ELSE()) otherwise = buildBlock(bodies.back());
        for (std::size_t i = conditions.size() - 1; i > 0; --i) {
            const auto location = locationOf(branch->ELIF(i - 1)->getSymbol());
            auto nested = std::make_unique<If>(
                location, std::move(expressions[i]), std::move(blocks[i]),
                std::move(otherwise));
            otherwise.emplace(location);
            otherwise->statements.push_back(std::move(nested));
        }
        return std::make_unique<If>(
            locationOf(branch->getStart()), std::move(expressions.front()),
            std::move(blocks.front()), std::move(otherwise));
    }
    if (auto* loop = context->whileStatement()) {
        return std::make_unique<Loop>(
            locationOf(loop->getStart()), LoopKind::While,
            buildExpression(loop->expr()), buildBlock(loop->block()));
    }
    if (auto* loop = context->doStatement()) {
        return std::make_unique<Loop>(
            locationOf(loop->getStart()),
            loop->UNTIL() ? LoopKind::DoUntil : LoopKind::DoWhile,
            buildExpression(loop->expr()), buildBlock(loop->block()));
    }
    return makeNode<Break>(context->breakStatement());
}

std::vector<Parameter> buildParameters(Parser::ArgListContext* list) {
    std::vector<Parameter> parameters;
    if (!list) return parameters;
    for (auto* parameter : list->argDef()) {
        std::optional<LiteralExpr> defaultValue;
        if (auto* literal = parameter->literal())
            defaultValue = buildLiteral(literal->getStart());
        parameters.push_back({parameter->IDENTIFIER()->getText(),
                              buildType(parameter->typeRef()),
                              locationOf(parameter->getStart()),
                              std::move(defaultValue)});
    }
    return parameters;
}

std::unique_ptr<Function> buildFunction(Parser::FunctionDeclContext* context) {
    auto* signature = context->funcSignature();
    auto functionName = signature->IDENTIFIER()->getText();
    auto returnType = buildType(signature->typeRef());
    auto parameters = buildParameters(signature->argList());
    std::optional<std::string> typeParameter;
    if (auto* parameter = signature->externalTypeParameter()) {
        auto* name = parameter->IDENTIFIER()->getSymbol();
        if (!context->DECLARE()) {
            const auto location = locationOf(name);
            throw ParseError{location.line, location.column,
                             "Type parameters require an external declaration"};
        }
        typeParameter = name->getText();
    }
    std::optional<ExternalFunction> external;
    if (context->DECLARE()) {
        const auto unquote = [](auto* token) {
            const auto text = token->getSymbol()->getText();
            return text.substr(1, text.size() - 2);
        };
        external = ExternalFunction{
            unquote(context->STRING_LIT(0)),
            context->ALIAS() ? unquote(context->STRING_LIT(1)) : functionName,
            std::move(typeParameter)};
    }
    std::unique_ptr<Block> body;
    if (auto* definition = context->functionBody())
        body = std::make_unique<Block>(buildBlock(definition->block()));
    return std::make_unique<Function>(
        locationOf(context->getStart()), std::move(functionName),
        std::move(parameters), std::move(returnType), std::move(external),
        std::move(body));
}

Class buildClass(Parser::ClassDeclContext* context) {
    Class result{};
    result.name = context->IDENTIFIER()->getText();
    result.location = locationOf(context->getStart());
    if (auto* parameters = context->identifierList())
        for (auto* name : parameters->IDENTIFIER())
            result.parameters.push_back(name->getText());
    if (auto* parent = context->namedType())
        result.parent = buildNamedType(parent);
    for (auto* member : context->classMember()) {
        const bool isPrivate = member->PRIVATE() != nullptr;
        if (auto* field = member->variableDecl()) {
            const auto type = buildType(field->typeRef());
            for (auto* name : field->identifierList()->IDENTIFIER())
                result.fields.push_back({name->getText(), type,
                                         locationOf(name->getSymbol()),
                                         isPrivate});
        } else if (auto* constructor = member->constructorDecl()) {
            ExprPtr base;
            if (constructor->BASE())
                base = makeExpression(
                    constructor->BASE()->getSymbol(),
                    BaseExpr{buildArguments(constructor->exprList())});
            result.constructors.push_back(
                {locationOf(constructor->getStart()),
                 buildParameters(constructor->argList()), std::move(base),
                 buildBlock(constructor->block())});
        } else {
            result.methods.push_back(
                {buildFunction(member->functionDecl()), isPrivate});
        }
    }
    return result;
}

}  // namespace

std::unique_ptr<Program> buildTree(Parser::ProgramContext* program) {
    auto result = makeNode<Program>(program);
    for (auto* item : program->sourceItem()) {
        if (auto* function = item->functionDecl())
            result->functions.push_back(buildFunction(function));
        else
            result->classes.push_back(buildClass(item->classDecl()));
    }
    return result;
}

}  // namespace fetor::detail
