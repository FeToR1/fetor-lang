#pragma once

#include <variant>
#include <vector>

#include "fetor/cfg.h"
#include "fetor/image.h"

namespace fetor {

using GenerationResult =
    std::variant<vm::ProgramImage, std::vector<AnalysisError>>;

// Generates reachable functions with builtin scalar/array values from main().
// Fails without returning a partial image when analysis/code generation fails.
GenerationResult generate(const AnalysisResult& analysis);

}  // namespace fetor
