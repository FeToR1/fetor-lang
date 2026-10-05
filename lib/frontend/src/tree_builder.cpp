#include "tree_builder.h"

#include <string>
#include <utility>

namespace fetor::detail {
namespace {

using Tree = std::unique_ptr<Node>;

SourceLocation locationOf(const antlr4::Token* token) {
    if (!token) return {};
    return {token->getLine(), token->getCharPositionInLine()};
}

Tree makeNode(std::string kind, SourceLocation location, std::string value = {},
              std::optional<std::size_t> ruleIndex = {}) {
    return std::make_unique<Node>(
        Node{std::move(kind), std::move(value), {}, location, ruleIndex});
}

bool isOperatorChain(std::size_t rule) {
    return rule >= FETORParser::RuleAssignmentExpr &&
           rule <= FETORParser::RuleMultiplicativeExpr;
}

bool hasCompleteChain(antlr4::ParserRuleContext* context) {
    if (context->children.empty() || context->children.size() % 2 == 0) {
        return false;
    }
    for (std::size_t index = 0; index < context->children.size(); ++index) {
        if (index % 2 == 0) {
            if (!dynamic_cast<antlr4::ParserRuleContext*>(
                    context->children[index])) {
                return false;
            }
        } else if (!dynamic_cast<antlr4::tree::TerminalNode*>(
                       context->children[index])) {
            return false;
        }
    }
    return true;
}

Tree buildOperatorChain(antlr4::ParserRuleContext* context,
                        const FETORParser& parser) {
    Tree result = buildTree(context->children.front(), parser);
    for (std::size_t index = 1; index < context->children.size(); index += 2) {
        const std::string op = context->children[index]->getText();
        auto* token =
            dynamic_cast<antlr4::tree::TerminalNode*>(context->children[index]);
        Tree right = buildTree(context->children[index + 1], parser);
        if (result->kind == "operator" && result->value == op) {
            result->children.push_back(std::move(right));
        } else {
            Tree parent =
                makeNode("operator", locationOf(token->getSymbol()), op);
            parent->children.push_back(std::move(result));
            parent->children.push_back(std::move(right));
            result = std::move(parent);
        }
    }
    return result;
}

}  // namespace

Tree buildTree(antlr4::tree::ParseTree* tree, const FETORParser& parser) {
    if (auto* terminal = dynamic_cast<antlr4::tree::TerminalNode*>(tree)) {
        return makeNode("token", locationOf(terminal->getSymbol()),
                        terminal->getText());
    }

    auto* context = dynamic_cast<antlr4::ParserRuleContext*>(tree);
    const std::size_t rule = context->getRuleIndex();
    if (isOperatorChain(rule) && hasCompleteChain(context)) {
        return buildOperatorChain(context, parser);
    }

    Tree result = makeNode(parser.getRuleNames()[rule],
                           locationOf(context->getStart()), {}, rule);
    for (auto* child : context->children) {
        if (auto* terminal = dynamic_cast<antlr4::tree::TerminalNode*>(child);
            terminal &&
            terminal->getSymbol()->getType() == antlr4::Token::EOF) {
            continue;
        }
        result->children.push_back(buildTree(child, parser));
    }
    return result;
}

}  // namespace fetor::detail
