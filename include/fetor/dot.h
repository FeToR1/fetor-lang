#pragma once

#include <iosfwd>

#include "fetor/tree.h"

namespace fetor {

void writeDot(const Node& tree, std::ostream& output);

}  // namespace fetor
