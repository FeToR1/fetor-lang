#include "fetor/cfg.h"

#include <algorithm>
#include <utility>

#include "initialization.h"
#include "ops.h"

namespace fetor {
namespace {

template <typename Action>
void forEachTarget(BasicBlock& block, Action action) {
    if (auto* computation = std::get_if<Computation>(&block.terminator)) {
        action(computation->target);
    } else if (auto* jump = std::get_if<Jump>(&block.terminator)) {
        action(jump->target);
    } else if (auto* branch = std::get_if<Branch>(&block.terminator)) {
        action(branch->trueTarget);
        action(branch->falseTarget);
    }
}

// Remove unreachable continuations after break/results and number reachable blocks.
void compact(FunctionCFG& graph) {
    std::vector<BlockId> order{graph.entry};
    std::vector<bool> seen(graph.blocks.size());
    seen[graph.entry] = true;
    for (std::size_t i = 0; i < order.size(); ++i) {
        forEachTarget(graph.blocks[order[i]], [&](BlockId target) {
            if (!seen[target]) {
                seen[target] = true;
                order.push_back(target);
            }
        });
    }
    std::stable_partition(order.begin(), order.end(), [&](BlockId id) {
        return !std::holds_alternative<Exit>(graph.blocks[id].terminator);
    });
    std::vector<BlockId> ids(graph.blocks.size());
    for (std::size_t i = 0; i < order.size(); ++i) ids[order[i]] = i;
    std::vector<BasicBlock> blocks;
    for (const auto id : order) {
        auto block = std::move(graph.blocks[id]);
        forEachTarget(block, [&](BlockId& target) { target = ids[target]; });
        blocks.push_back(std::move(block));
    }
    graph.entry = ids[graph.entry];
    graph.blocks = std::move(blocks);
}

class CFGBuilder : public Visitor {
   public:
    CFGBuilder(const Function& function, const std::string& sourceName,
               const detail::ExpressionTypes& types,
               const detail::DeclarationBindings& declarations,
               std::vector<AnalysisError>& errors)
        : errors_(errors), ops_(types, declarations) {
        graph_.sourceName = sourceName;
        graph_.function = &function;
    }

    FunctionCFG build() {
        graph_.entry = build(*graph_.function->body, addBlock(Exit{}));
        compact(graph_);
        return std::move(graph_);
    }

    void visit(const Block& block) override {
        // Build backwards: the next statement's entry is already known.
        for (auto statement = block.statements.rbegin();
             statement != block.statements.rend(); ++statement)
            (*statement)->accept(*this);
    }

    void visit(const Declaration& declaration) override {
        compute(ops_.build(declaration));
    }

    void visit(const Expression& expression) override {
        compute(ops_.build(expression));
    }

    void visit(const Result& result) override {
        next_ = addBlock(Return{ops_.build(*result.value)});
    }

    void visit(const If& branch) override {
        const auto afterBlock = next_;
        const auto thenBlock = build(branch.thenBody, afterBlock);
        const auto elseBlock = branch.elseBody.has_value()
                                   ? build(*branch.elseBody, afterBlock) : afterBlock;
        next_ = addBlock(Branch{ops_.build(*branch.condition), thenBlock, elseBlock});
    }

    void visit(const Loop& loop) override {
        const auto afterBlock = next_;
        const auto conditionBlock = addBlock(Exit{});  // Filled after the body.
        breakTargets_.push_back(afterBlock);
        const auto bodyBlock = build(loop.body, conditionBlock);
        breakTargets_.pop_back();

        const bool until = loop.kind == LoopKind::DoUntil;
        graph_.blocks[conditionBlock].terminator =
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
    BlockId next_ = 0;  // Entry of the continuation already built.
    std::vector<BlockId> breakTargets_;

    template <typename Terminator>
    BlockId addBlock(Terminator terminator) {
        graph_.blocks.push_back({std::move(terminator)});
        return graph_.blocks.size() - 1;
    }

    BlockId build(const Block& body, BlockId next) {
        next_ = next;
        body.accept(*this);
        return next_;
    }

    void compute(std::unique_ptr<Op> operation) {
        next_ = addBlock(Computation{std::move(operation), next_});
    }
};

}  // namespace

AnalysisResult analyze(std::vector<SourceFile> files) {
    AnalysisResult result;
    result.files = std::move(files);
    const auto types = detail::checkTypes(result.files, result.errors);
    for (const auto& file : result.files) {
        if (!file.tree) {
            result.errors.push_back(
                {file.name, {}, "Missing AST for input file"});
            continue;
        }
        for (const auto& function : file.tree->functions) {
            if (!function->body) continue;
            if (types.invalidFunctions.count(function.get())) continue;
            const auto errorsBefore = result.errors.size();
            CFGBuilder builder(*function, file.name, types.expressions,
                               types.declarations, result.errors);
            auto graph = builder.build();
            if (result.errors.size() != errorsBefore) continue;
            graph.parameterIds = types.parameterIds.at(function.get());
            // compact() leaves only blocks reachable from the function entry.
            const bool missingResult = std::any_of(
                graph.blocks.begin(), graph.blocks.end(), [](const BasicBlock& block) {
                    return std::holds_alternative<Exit>(block.terminator);
                });
            if (missingResult) {
                result.errors.push_back(
                    {file.name, function->location,
                     "Function '" + function->name + "' may finish without a result"});
                continue;
            }
            detail::checkInitialization(graph, result.errors);
            if (result.errors.size() == errorsBefore)
                result.functions.push_back(std::move(graph));
        }
    }
    result.callGraph = buildCallGraph(result);
    return result;
}

}  // namespace fetor
