#pragma once

#include <cstddef>
#include <map>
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

using Statement = std::variant<LocalDeclaration, OpPtr>;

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
    std::map<std::string, std::string> displayNames;
    std::set<std::pair<std::string, std::string>> edges;  // Caller, callee.
};

struct ClassLayout {
    Type type;
    std::optional<Type> parent;
    std::vector<Field> fields;
    std::vector<const Function*> methods;  // Virtual slots, in ABI order.
};

struct MemberFunction {
    std::string source;
    std::unique_ptr<Function> signature;
    std::unique_ptr<Expression> implicitBaseCall;
};
struct AnalysisResult {
    // Owns function signatures referenced by graphs; each graph owns its Ops.
    std::vector<SourceFile> files;
    std::vector<MemberFunction> memberFunctions;
    std::vector<ClassLayout> classes;
    std::vector<FunctionCFG> functions;
    std::vector<AnalysisError> errors;
    CallGraph callGraph;
};

CallGraph buildCallGraph(const AnalysisResult& analysis);

// Takes ownership of the ASTs. Functions with analysis errors have no CFG.
AnalysisResult analyze(std::vector<SourceFile> files);

}  // namespace fetor
