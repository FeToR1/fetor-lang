#pragma once

#include <variant>
#include <vector>

#include "fetor/cfg.h"
#include "fetor/ir.h"

namespace fetor {

using GenerationResult = std::variant<vm::Program, std::vector<AnalysisError>>;

// Builds machine IR for reachable functions, optimizes it, then checks
// capacity. Returns no partial program on analysis/code generation errors.
GenerationResult generate(const AnalysisResult& analysis,
                          bool optimizeIR = true);

}  // namespace fetor
