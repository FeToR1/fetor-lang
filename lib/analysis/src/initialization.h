#pragma once

#include "fetor/cfg.h"

namespace fetor::detail {

// Uses explicit parameter bindings and reachable CFG blocks; no AST or prior
// compaction is required. The graph must have a valid entry and block targets.
std::vector<std::set<LocalId>> checkInitialization(
    const FunctionCFG& graph, std::vector<AnalysisError>& errors);

}  // namespace fetor::detail
