#pragma once

#include <cstddef>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "fetor/op.h"
#include "fetor/source.h"

namespace fetor {

using BlockId = std::size_t;  // Index in FunctionCFG::blocks.

struct Exit {};

struct Jump {
    BlockId target;
};

struct LocalDeclaration {
    SourceLocation location;
    Type type;
    std::vector<LocalBinding> variables;
};

struct PrintValue {
    OpPtr value;
    OpPtr newline;            // Omitted means true.
    SourceLocation location;  // The print keyword, before either expression.
};

using Statement = std::variant<LocalDeclaration, OpPtr, PrintValue>;

struct Execute {
    Statement statement;
    BlockId target;
};

struct Return {
    std::unique_ptr<Op> value;
};

struct Branch {
    std::unique_ptr<Op> condition;
    BlockId trueTarget;
    BlockId falseTarget;
};

struct BasicBlock {
    // Return evaluates a result and has no successor; Exit is valueless
    // fallthrough.
    std::variant<Exit, Execute, Jump, Branch, Return> terminator;
    std::vector<LocalId>
        visible;  // Nearest lexical bindings before this statement.
    std::set<LocalId> initialized;  // Definitely initialized at block entry.
};

struct FunctionCFG {
    std::string sourceName;
    const Function* function = nullptr;  // Name and signature from the AST.
    std::vector<LocalId>
        parameterIds;  // Explicit bindings, in signature order.
    std::vector<BasicBlock> blocks;
    BlockId entry = 0;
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
