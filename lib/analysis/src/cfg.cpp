#include "fetor/cfg.h"

#include <algorithm>
#include <utility>

#include "ast_validation.h"
#include "cfg_traversal.h"
#include "fetor/utils/scope_exit.h"
#include "initialization.h"
#include "ops.h"

namespace fetor {
namespace {

// Remove unreachable continuations after break/results and number reachable
// blocks.
void compact(FunctionCFG& graph) {
    auto order = detail::reachableBlocks(graph);
    std::stable_partition(order.begin(), order.end(), [&](BlockId id) {
        return !std::holds_alternative<Exit>(
            graph.blocks[index(id)].terminator);
    });
    std::vector<BlockId> ids(graph.blocks.size());
    for (std::size_t i = 0; i < order.size(); ++i)
        ids[index(order[i])] = BlockId{i};
    std::vector<BasicBlock> blocks;
    for (const auto id : order) {
        auto block = std::move(graph.blocks[index(id)]);
        detail::forEachTarget(
            block, [&](BlockId& target, bool) { target = ids[index(target)]; });
        blocks.push_back(std::move(block));
    }
    graph.entry = ids[index(graph.entry)];
    graph.blocks = std::move(blocks);
}

class CFGBuilder : public Visitor {
   public:
    CFGBuilder(const Function& function, const std::string& sourceName,
               const detail::FunctionTypes& types,
               std::vector<AnalysisError>& errors)
        : errors_(errors),
          ops_(types),
          declarations_(types.declarations),
          localTypes_(types.localTypes),
          visible_(types.visible) {
        graph_.sourceName = sourceName;
        graph_.function = &function;
    }

    FunctionCFG build(const Block& body, const Expression* baseCall) {
        next_ = build(body, addBlock(Exit{}));
        if (baseCall) visit(*baseCall);
        graph_.entry = next_;
        detail::validateCFG(graph_);
        compact(graph_);
        detail::validateCFG(graph_);
        return std::move(graph_);
    }

    void visit(const Block& block) override {
        // Build backwards: the next statement's entry is already known.
        for (auto statement = block.statements.rbegin();
             statement != block.statements.rend(); ++statement)
            (*statement)->accept(*this);
    }

    void visit(const Declaration& declaration) override {
        LocalDeclaration local{
            declaration.location, localTypes_.at(&declaration), {}};
        const auto& bindings = declarations_.at(&declaration);
        for (std::size_t i = 0; i < declaration.names.size(); ++i)
            local.variables.push_back({bindings.at(i), declaration.names[i]});
        append(std::move(local));
    }

    void visit(const Expression& expression) override {
        append(ops_.build(expression), &expression);
    }

    void visit(const Result& result) override {
        next_ = addBlock(Return{ops_.build(*result.value)}, &result);
    }

    void visit(const If& branch) override {
        const auto afterBlock = next_;
        const auto thenBlock = build(branch.thenBody, afterBlock);
        const auto elseBlock = branch.elseBody.has_value()
                                   ? build(*branch.elseBody, afterBlock)
                                   : afterBlock;
        next_ = addBlock(
            Branch{ops_.build(*branch.condition), thenBlock, elseBlock},
            &branch);
    }

    void visit(const Loop& loop) override {
        const auto afterBlock = next_;
        const auto conditionBlock =
            addBlock(Exit{}, &loop);  // Filled after the body.
        breakTargets_.push_back(afterBlock);
        const ScopeExit restoreBreakTarget([&] { breakTargets_.pop_back(); });
        const auto bodyBlock = build(loop.body, conditionBlock);

        const bool until = loop.kind == LoopKind::DoUntil;
        graph_.blocks[index(conditionBlock)].terminator =
            Branch{ops_.build(*loop.condition), until ? afterBlock : bodyBlock,
                   until ? bodyBlock : afterBlock};
        next_ = loop.kind == LoopKind::While ? conditionBlock : bodyBlock;
    }

    void visit(const Break& statement) override {
        if (breakTargets_.empty()) {
            errors_.push_back(
                {graph_.sourceName, statement.location, "break outside loop"});
            return;
        }
        next_ = breakTargets_.back();
    }

    void visit(const Program&) override {}
    void visit(const Function&) override {}

   private:
    std::vector<AnalysisError>& errors_;
    FunctionCFG graph_;
    detail::OpBuilder ops_;
    const detail::DeclarationBindings& declarations_;
    const std::unordered_map<const Declaration*, Type>& localTypes_;
    const detail::VisibleBindings& visible_;
    BlockId next_{};  // Entry of the continuation already built.
    std::vector<BlockId> breakTargets_;

    template <typename Terminator>
    BlockId addBlock(Terminator terminator, const Node* source = nullptr) {
        BasicBlock block{std::move(terminator), {}, {}};
        const auto found = visible_.find(source);
        if (found != visible_.end()) block.visible = found->second;
        graph_.blocks.push_back(std::move(block));
        return BlockId{graph_.blocks.size() - 1};
    }

    BlockId build(const Block& body, BlockId next) {
        next_ = next;
        body.accept(*this);
        return next_;
    }

    void append(Statement statement, const Node* source = nullptr) {
        next_ = addBlock(Execute{std::move(statement), next_}, source);
    }
};

}  // namespace

AnalysisResult analyze(std::vector<SourceFile> files) {
    AnalysisResult result;
    result.files = std::move(files);
    bool validAst = true;
    for (const auto& file : result.files) {
        if (!file.tree)
            result.errors.push_back(
                {file.name, {}, "Missing AST for input file"});
        else if (!detail::validateAst(file, result.errors))
            validAst = false;
    }
    if (!validAst) return result;
    const auto functions = detail::checkTypes(result);
    for (const auto& checked : functions) {
        const auto& function = *checked.function;
        const auto errorsBefore = result.errors.size();
        CFGBuilder builder(function, checked.source, checked.types,
                           result.errors);
        auto graph = builder.build(*checked.body, checked.baseCall);
        if (result.errors.size() != errorsBefore) continue;
        graph.parameterIds = checked.types.parameterIds;
        const bool missingResult =
            !function.isConstructor() &&
            std::any_of(
                graph.blocks.begin(), graph.blocks.end(),
                [](const BasicBlock& block) {
                    return std::holds_alternative<Exit>(block.terminator);
                });
        if (missingResult) {
            result.errors.push_back(
                {checked.source, function.location,
                 "Function '" +
                     (function.displayName.empty() ? function.name
                                                   : function.displayName) +
                     "' may finish without a result"});
            continue;
        }
        const auto initialized =
            detail::checkInitialization(graph, result.errors);
        for (std::size_t id = 0; id < graph.blocks.size(); ++id)
            graph.blocks[id].initialized = initialized[id];
        if (result.errors.size() == errorsBefore)
            result.functions.push_back(std::move(graph));
    }
    result.callGraph = buildCallGraph(result);
    return result;
}

}  // namespace fetor
