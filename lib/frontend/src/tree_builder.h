#pragma once

#include <memory>

#include "FETORParser.h"
#include "fetor/tree.h"

namespace fetor::detail {

std::unique_ptr<Node> buildTree(antlr4::tree::ParseTree* tree,
                                const FETORParser& parser);

}  // namespace fetor::detail
