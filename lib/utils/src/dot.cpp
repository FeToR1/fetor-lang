#include "fetor/dot.h"

#include <ostream>
#include <string>

namespace fetor {
namespace {

std::string escapeDot(const std::string& text) {
    std::string escaped;
    for (char character : text) {
        switch (character) {
            case '\\':
                escaped += "\\\\";
                break;
            case '"':
                escaped += "\\\"";
                break;
            case '\n':
                escaped += "\\n";
                break;
            case '\r':
                escaped += "\\r";
                break;
            case '\t':
                escaped += "\\t";
                break;
            default:
                escaped += character;
        }
    }
    return escaped;
}

std::string typeText(const Type& type) {
    std::string result = type.name;
    for (const auto rank : type.ranks) {
        result += '(';
        for (std::size_t i = 1; i < rank; ++i) result += ',';
        result += ')';
    }
    return result;
}

class DotWriter : public Visitor {
   public:
    explicit DotWriter(std::ostream& output) : output_(output) {}

    void visit(const Program& program) override {
        const auto id = node("program");
        for (const auto& function : program.functions) edge(id, *function);
    }

    void visit(const Function& function) override {
        std::string label = "function: " + function.name + '(';
        for (std::size_t i = 0; i < function.parameters.size(); ++i) {
            if (i) label += ", ";
            const auto& parameter = function.parameters[i];
            label += parameter.name;
            if (parameter.type) label += " as " + typeText(*parameter.type);
        }
        label += ')';
        if (function.returnType)
            label += " as " + typeText(*function.returnType);
        const auto id = node(label);
        if (function.body) edge(id, *function.body, "body");
    }

    void visit(const Block& block) override {
        const auto id = node("block");
        for (const auto& statement : block.statements) edge(id, *statement);
    }

    void visit(const Declaration& declaration) override {
        std::string label = "dim: ";
        for (std::size_t i = 0; i < declaration.names.size(); ++i) {
            if (i) label += ", ";
            label += declaration.names[i];
        }
        node(label + " as " + typeText(declaration.type));
    }

    void visit(const If& branch) override {
        const auto id = node("if");
        edge(id, *branch.condition, "condition");
        edge(id, branch.thenBody, "then");
        if (branch.elseBody) edge(id, *branch.elseBody, "else");
    }

    void visit(const Loop& loop) override {
        const char* label = "while";
        if (loop.kind == LoopKind::DoWhile) label = "do while";
        if (loop.kind == LoopKind::DoUntil) label = "do until";
        const auto id = node(label);
        edge(id, *loop.condition, "condition");
        edge(id, loop.body, "body");
    }

    void visit(const Break&) override { node("break"); }

    void visit(const Expression& expression) override {
        const char* label = "name";
        switch (expression.kind) {
            case ExpressionKind::Name:
                break;
            case ExpressionKind::Literal:
                label = "literal";
                break;
            case ExpressionKind::Unary:
                label = "unary";
                break;
            case ExpressionKind::Binary:
                label = "operator";
                break;
            case ExpressionKind::CallOrIndex:
                label = "callOrIndexer";
                break;
        }
        const auto id =
            node(std::string(label) +
                 (expression.value.empty() ? "" : ": " + expression.value));
        for (const auto& operand : expression.operands) edge(id, *operand);
    }

   private:
    std::ostream& output_;
    std::size_t nextId_ = 0;

    std::size_t node(const std::string& label) {
        const auto id = nextId_++;
        output_ << "  n" << id << " [label=\"" << escapeDot(label) << "\"];\n";
        return id;
    }

    void edge(std::size_t parent, const Node& child,
              const std::string& role = {}) {
        const auto id = nextId_;
        child.accept(*this);
        output_ << "  n" << parent << " -> n" << id;
        if (!role.empty()) output_ << " [label=\"" << role << "\"]";
        output_ << ";\n";
    }
};

}  // namespace

void writeDot(const Node& tree, std::ostream& output) {
    output << "digraph FETOR {\n";
    DotWriter writer(output);
    tree.accept(writer);
    output << "}\n";
}

}  // namespace fetor
