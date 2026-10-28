#include "fetor/dot.h"

#include <ostream>
#include <string>

#include "fetor/cfg.h"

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

std::string functionText(const Function& function) {
    std::string label = "function: " + function.name + '(';
    for (std::size_t i = 0; i < function.parameters.size(); ++i) {
        if (i) label += ", ";
        const auto& parameter = function.parameters[i];
        label += parameter.name + " as " + typeText(parameter.type);
    }
    label += ')';
    label += " as " + typeText(function.returnType);
    return label;
}

class DotWriter : public Visitor {
   public:
    explicit DotWriter(std::ostream& output) : output_(output) {}

    std::size_t write(const Node& tree) {
        const auto id = nextId_;
        tree.accept(*this);
        return id;
    }

    std::size_t write(const Op& operation) {
        const char* label = "operator";
        switch (operation.kind) {
            case OpKind::Declare: label = "declare"; break;
            case OpKind::Name: label = "name"; break;
            case OpKind::Literal: label = "literal"; break;
            case OpKind::Unary: label = "unary"; break;
            case OpKind::Binary: label = "operator"; break;
            case OpKind::Call: label = "call"; break;
            case OpKind::Index: label = "index"; break;
        }
        std::string text = label;
        if (!operation.value.empty()) text += ": " + operation.value;
        if (operation.type.has_value()) text += " as " + typeText(*operation.type);
        const auto id = node(text);
        for (std::size_t i = 0; i < operation.operands.size(); ++i) {
            const auto child = write(*operation.operands[i]);
            output_ << "  n" << id << " -> n" << child << " [label=\"";
            if (operation.kind == OpKind::Call)
                output_ << (i == 0 ? "callee" : "arg " + std::to_string(i));
            else if (operation.kind == OpKind::Index)
                output_ << (i == 0 ? "base" : "index " + std::to_string(i));
            else
                output_ << "operand " << i + 1;
            output_ << "\"];\n";
        }
        return id;
    }

    void visit(const Program& program) override {
        const auto id = node("program");
        for (const auto& function : program.functions) edge(id, *function);
    }

    void visit(const Function& function) override {
        const auto id = node(functionText(function));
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
        if (branch.elseBody.has_value()) edge(id, *branch.elseBody, "else");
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

    void visit(const Result& result) override {
        const auto id = node("result");
        edge(id, *result.value, "value");
    }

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

void writeDot(const FunctionCFG& graph, std::ostream& output) {
    auto targetName = [&](BlockId id) {
        return std::holds_alternative<Exit>(graph.blocks[id].terminator)
                   ? std::string("exit") : "b" + std::to_string(id);
    };
    output << "digraph FETOR_CFG {\n"
           << "  graph [label=\""
           << escapeDot(graph.sourceName + "\n" + functionText(*graph.function))
           << "\", labelloc=t];\n"
           << "  entry [shape=point];\n"
           << "  exit [shape=doublecircle, label=\"exit\"];\n"
           << "  entry -> " << targetName(graph.entry) << " [penwidth=2];\n";
    DotWriter writer(output);
    for (BlockId id = 0; id < graph.blocks.size(); ++id) {
        const auto& block = graph.blocks[id];
        if (std::holds_alternative<Exit>(block.terminator)) continue;
        output << "  subgraph cluster_b" << id << " {\n"
               << "    label=\"\";\n"
               << "    b" << id << " [shape=box, label=\"B" << id << "\"];\n";
        auto operation = [&](const Op& tree, const std::string& role) {
            const auto root = writer.write(tree);
            output << "    b" << id << " -> n" << root
                   << " [style=dashed, arrowhead=none, label=\"" << role
                   << "\"];\n";
        };
        if (const auto* computation = std::get_if<Computation>(&block.terminator))
            operation(*computation->operation, "operation");
        else if (const auto* branch = std::get_if<Branch>(&block.terminator))
            operation(*branch->condition, "condition");
        else if (const auto* result = std::get_if<Return>(&block.terminator))
            operation(*result->value, "result");
        output << "  }\n";

        auto transition = [&](const std::string& target,
                              const char* label = "") {
            output << "  b" << id << " -> " << target
                   << " [penwidth=2, label=\"" << label << "\"];\n";
        };
        if (const auto* computation = std::get_if<Computation>(&block.terminator)) {
            transition(targetName(computation->target));
        } else if (const auto* jump = std::get_if<Jump>(&block.terminator)) {
            transition(targetName(jump->target));
        } else if (const auto* branch =
                       std::get_if<Branch>(&block.terminator)) {
            transition(targetName(branch->trueTarget), "true");
            transition(targetName(branch->falseTarget), "false");
        } else {
            transition("exit", "result");
        }
    }
    output << "}\n";
}

void writeDot(const CallGraph& graph, std::ostream& output) {
    output << "digraph FETOR_CALLS {\n";
    for (const auto& name : graph.functions)
        output << "  \"" << escapeDot(name) << "\";\n";
    for (const auto& [caller, callee] : graph.edges)
        output << "  \"" << escapeDot(caller) << "\" -> \"" << escapeDot(callee)
               << "\";\n";
    output << "}\n";
}

}  // namespace fetor
