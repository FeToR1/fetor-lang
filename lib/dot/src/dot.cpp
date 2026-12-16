#include "fetor/dot.h"

#include <ostream>
#include <string>

#include "fetor/cfg.h"
#include "fetor/utils/overloaded.h"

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

std::string functionText(const Function& function) {
    const auto& name =
        function.displayName.empty() ? function.name : function.displayName;
    std::string label = (function.isConstructor() ? "" : "function: ") + name;
    if (function.external && function.external->typeParameter)
        label += '{' + *function.external->typeParameter + '}';
    label += '(';
    for (std::size_t i = 0; i < function.parameters.size(); ++i) {
        if (i) label += ", ";
        const auto& parameter = function.parameters[i];
        label += parameter.name + " as " + parameter.type.toString();
        if (parameter.defaultValue)
            label += " = " + parameter.defaultValue->spelling;
    }
    label += ')';
    if (!function.isConstructor())
        label += " as " + function.returnType.toString();
    if (function.external) {
        label += " lib " + function.external->library;
        if (function.external->symbol != function.name)
            label += " alias " + function.external->symbol;
    }
    return label;
}

std::string label(const NameExpr& name) { return "name: " + name.name; }
std::string label(const LocalBinding& local) { return "name: " + local.name; }
std::string label(const LiteralExpr& literal) {
    return "literal: " + literal.spelling;
}
std::string label(const LiteralOp& literal) {
    return "literal: " + literal.spelling;
}
std::string label(const ConvertOp&) { return "convert"; }
std::string label(const ArrayOp&) { return "array"; }
std::string label(const AssignExpr&) { return "operator: ="; }
std::string label(const AssignOp&) { return "operator: ="; }
std::string label(const ApplyExpr& call) {
    return call.typeArgument ? "call{" + call.typeArgument->toString() + '}'
                             : "callOrIndexer";
}
std::string label(const CallOp& call) {
    const auto* external = std::get_if<CallOp::GenericExternal>(&call.dispatch);
    return external ? "call{" + external->typeArgument.toString() + '}'
                    : "call";
}
std::string label(const NewExpr& creation) {
    return creation.type ? "new " + creation.type->toString() : "new";
}
std::string label(const BaseExpr&) { return "base"; }
std::string label(const MemberExpr& member) { return "." + member.name; }
std::string label(const FieldOp& field) { return "." + field.name; }
std::string label(const ObjectOp&) { return "new"; }
std::string label(const IndexOp&) { return "index"; }
template <typename T>
std::string label(const UnaryNode<T>& unary) {
    return std::string("unary: ") + spelling(unary.operation);
}
template <typename T>
std::string label(const ChainNode<T>& chain) {
    return std::string("operator: ") + spelling(chain.operation);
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
        return std::visit(
            [&](const auto& node) { return write(node, operation.type); },
            operation.data);
    }

    std::size_t write(const OpPtr& operation) { return write(*operation); }

    std::size_t write(const LocalDeclaration& declaration) {
        const auto id = node("declare as " + declaration.type.toString());
        for (std::size_t i = 0; i < declaration.variables.size(); ++i)
            edge(id, write(declaration.variables[i], declaration.type),
                 "operand " + std::to_string(i + 1));
        return id;
    }

    void visit(const Program& program) override {
        const auto id = node("program");
        for (const auto& function : program.functions) edge(id, *function);
        for (const auto& type : program.classes) {
            const auto classId = node("class " + type.name);
            edge(id, classId, {});
            for (const auto& parameter : type.parameters)
                edge(classId, node(parameter), "type parameter");
            if (type.parent)
                edge(classId, node(type.parent->toString()), "extends");
            for (const auto& field : type.fields)
                edge(classId, node(field.name + " as " + field.type.toString()),
                     "field");
            for (const auto& method : type.methods)
                edge(classId, *method.function);
            for (const auto& constructor : type.constructors) {
                const auto constructorId = node("constructor");
                edge(classId, constructorId, {});
                if (constructor.baseCall)
                    edge(constructorId, *constructor.baseCall);
                edge(constructorId, constructor.body);
            }
        }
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
        node(label + " as " + declaration.type.toString());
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
        const auto id = node(std::visit(
            [](const auto& data) { return label(data); }, expression.data));
        forEachOperand(expression,
                       [&](const Expression& operand) { edge(id, operand); });
    }

   private:
    std::ostream& output_;
    std::size_t nextId_ = 0;

    std::size_t node(const std::string& label) {
        const auto id = nextId_++;
        output_ << "  n" << id << " [label=\"" << escapeDot(label) << "\"];\n";
        return id;
    }

    void edge(std::size_t parent, std::size_t child, const std::string& role) {
        output_ << "  n" << parent << " -> n" << child;
        if (!role.empty()) output_ << " [label=\"" << role << "\"]";
        output_ << ";\n";
    }

    void edge(std::size_t parent, const Node& child,
              const std::string& role = {}) {
        const auto id = nextId_;
        child.accept(*this);
        edge(parent, id, role);
    }

    void operand(std::size_t parent, const Op& child, const std::string& role) {
        edge(parent, write(child), role);
    }

    template <typename T>
    std::size_t write(const T& data, const Type& type) {
        const auto id = node(label(data) + " as " + type.toString());
        children(id, data, type);
        return id;
    }

    void children(std::size_t, const LocalBinding&, const Type&) {}
    void children(std::size_t, const LiteralOp&, const Type&) {}
    void children(std::size_t id, const ConvertOp& conversion, const Type&) {
        operand(id, *conversion.value, "value");
    }
    void children(std::size_t id, const ArrayOp& array, const Type&) {
        std::size_t i = 0;
        forEachOperand(array, [&](const Op& child) {
            operand(id, child, "dimension " + std::to_string(++i));
        });
    }
    void children(std::size_t id, const UnaryOp& unary, const Type&) {
        operand(id, *unary.operand, "operand 1");
    }
    void children(std::size_t id, const ChainOp& chain, const Type&) {
        std::size_t i = 0;
        forEachOperand(chain, [&](const Op& child) {
            operand(id, child, "operand " + std::to_string(++i));
        });
    }
    void children(std::size_t id, const IndexOp& index, const Type&) {
        operand(id, *index.base, "base");
        for (std::size_t i = 0; i < index.indices.size(); ++i)
            operand(id, *index.indices[i], "index " + std::to_string(i + 1));
    }
    void children(std::size_t id, const FieldOp& field, const Type&) {
        operand(id, *field.object, "receiver");
    }
    void children(std::size_t id, const ObjectOp& object, const Type&) {
        callChildren(id, object.constructor, object.arguments);
    }
    void children(std::size_t id, const AssignOp& assignment,
                  const Type& type) {
        const auto target =
            std::visit([&](const auto& place) { return write(place, type); },
                       assignment.target);
        edge(id, target, "operand 1");
        operand(id, *assignment.value, "operand 2");
    }
    void children(std::size_t id, const CallOp& call, const Type&) {
        callChildren(id, call.function, call.arguments,
                     std::get_if<CallOp::Virtual>(&call.dispatch));
    }
    void callChildren(std::size_t id, const std::string& name,
                      const std::vector<OpPtr>& arguments,
                      const CallOp::Virtual* target = nullptr) {
        edge(id, node("name: " + name), "callee");
        std::size_t argument = 0;
        if (target)
            operand(id, target->receiver(),
                    "arg " + std::to_string(++argument));
        for (const auto& value : arguments)
            operand(id, *value, "arg " + std::to_string(++argument));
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
        return std::holds_alternative<Exit>(graph.blocks[index(id)].terminator)
                   ? std::string("exit")
                   : "b" + std::to_string(index(id));
    };
    output << "digraph FETOR_CFG {\n"
           << "  graph [label=\""
           << escapeDot(graph.sourceName + "\n" + functionText(*graph.function))
           << "\", labelloc=t];\n"
           << "  entry [shape=point];\n"
           << "  exit [shape=doublecircle, label=\"exit\"];\n"
           << "  entry -> " << targetName(graph.entry) << " [penwidth=2];\n";
    DotWriter writer(output);
    for (std::size_t id = 0; id < graph.blocks.size(); ++id) {
        const auto& block = graph.blocks[id];
        if (std::holds_alternative<Exit>(block.terminator)) continue;
        output << "  subgraph cluster_b" << id << " {\n"
               << "    label=\"\";\n"
               << "    b" << id << " [shape=box, label=\"B" << id << "\"];\n";
        auto operation = [&](const auto& tree, const std::string& role) {
            const auto root = writer.write(tree);
            output << "    b" << id << " -> n" << root
                   << " [style=dashed, arrowhead=none, label=\"" << role
                   << "\"];\n";
        };
        std::visit(
            Overloaded{
                [&](const Execute& execution) {
                    std::visit(
                        [&](const auto& node) { operation(node, "statement"); },
                        execution.statement);
                },
                [&](const Branch& branch) {
                    operation(*branch.condition, "condition");
                },
                [&](const Return& result) {
                    operation(*result.value, "value");
                },
                [](const Exit&) {},
                [](const Jump&) {},
            },
            block.terminator);
        output << "  }\n";

        auto transition = [&](const std::string& target,
                              const char* label = "") {
            output << "  b" << id << " -> " << target
                   << " [penwidth=2, label=\"" << label << "\"];\n";
        };
        std::visit(
            Overloaded{
                [&](const Execute& execution) {
                    transition(targetName(execution.target));
                },
                [&](const Jump& jump) { transition(targetName(jump.target)); },
                [&](const Branch& branch) {
                    transition(targetName(branch.trueTarget), "true");
                    transition(targetName(branch.falseTarget), "false");
                },
                [&](const Return&) { transition("exit", "return"); },
                [](const Exit&) {},
            },
            block.terminator);
    }
    output << "}\n";
}

void writeDot(const CallGraph& graph, std::ostream& output) {
    output << "digraph FETOR_CALLS {\n";
    for (const auto& name : graph.functions) {
        output << "  \"" << escapeDot(name) << '\"';
        if (const auto found = graph.displayNames.find(name);
            found != graph.displayNames.end())
            output << " [label=\"" << escapeDot(found->second) << "\"]";
        output << ";\n";
    }
    for (const auto& [caller, callee] : graph.edges)
        output << "  \"" << escapeDot(caller) << "\" -> \"" << escapeDot(callee)
               << "\";\n";
    output << "}\n";
}

}  // namespace fetor
