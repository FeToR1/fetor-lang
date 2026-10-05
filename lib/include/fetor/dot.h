#pragma once

#include <iosfwd>

#include "fetor/tree.h"

namespace fetor {

struct FunctionCFG;
struct CallGraph;

void writeDot(const Node& tree, std::ostream& output);
void writeDot(const FunctionCFG& graph, std::ostream& output);
void writeDot(const CallGraph& graph, std::ostream& output);

}  // namespace fetor
