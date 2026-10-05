#pragma once

#include <iosfwd>

#include "fetor/tree.h"

namespace fetor {

struct FunctionCFG;

void writeDot(const Node& tree, std::ostream& output);
void writeDot(const FunctionCFG& graph, std::ostream& output);

}  // namespace fetor
