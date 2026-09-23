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

std::size_t writeNode(const Node& node, std::ostream& output,
                      std::size_t& nextId) {
    const std::size_t id = nextId++;
    const std::string label =
        node.value.empty() ? node.kind : node.kind + ": " + node.value;
    output << "  n" << id << " [label=\"" << escapeDot(label) << "\"];\n";
    for (const auto& child : node.children) {
        const std::size_t childId = writeNode(*child, output, nextId);
        output << "  n" << id << " -> n" << childId << ";\n";
    }
    return id;
}

}  // namespace

void writeDot(const Node& tree, std::ostream& output) {
    output << "digraph FETOR {\n";
    std::size_t nextId = 0;
    writeNode(tree, output, nextId);
    output << "}\n";
}

}  // namespace fetor
