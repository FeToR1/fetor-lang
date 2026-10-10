#pragma once

#include <cstddef>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "fetor/op.h"
#include "fetor/tree.h"

namespace fetor {

struct SourceFile {
    std::string name;
    std::unique_ptr<Program> tree;
};

using BlockId = std::size_t;  // Index in FunctionCFG::blocks.

struct Exit {};

struct Jump {
    BlockId target;
};

struct Computation {
    std::unique_ptr<Op> operation;
    BlockId target;
};

struct Branch {
    std::unique_ptr<Op> condition;
    BlockId trueTarget;
    BlockId falseTarget;
};

struct BasicBlock {
    // Computation evaluates a tree and continues; Branch evaluates a condition.
    std::variant<Exit, Computation, Jump, Branch> terminator;
};

struct FunctionCFG {
    std::string sourceName;
    const Function* function = nullptr;  // Name and signature from the AST.
    std::vector<BasicBlock> blocks;
    BlockId entry = 0;
};

struct AnalysisError {
    std::string sourceName;
    SourceLocation location;
    std::string message;
};

struct CallGraph {
    std::set<std::string> functions;
    std::set<std::pair<std::string, std::string>> edges;  // Caller, callee.
};

struct AnalysisResult {
    // Owns function signatures referenced by graphs; each graph owns its Ops.
    std::vector<SourceFile> files;
    std::vector<FunctionCFG> functions;
    std::vector<AnalysisError> errors;
    CallGraph callGraph;
};

CallGraph buildCallGraph(const AnalysisResult& analysis);

// Takes ownership of the ASTs. Functions with analysis errors have no CFG.
AnalysisResult analyze(std::vector<SourceFile> files);

}  // namespace fetor
