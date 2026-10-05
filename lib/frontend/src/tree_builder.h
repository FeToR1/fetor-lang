#pragma once

#include <memory>

#include "FETORParser.h"
#include "fetor/tree.h"

namespace fetor::detail {

std::unique_ptr<Program> buildTree(FETORParser::ProgramContext* program);

}  // namespace fetor::detail
