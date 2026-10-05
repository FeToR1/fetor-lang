#include "fetor/cfg.h"

#include <optional>
#include <utility>

namespace fetor {
namespace {

class CFGBuilder : public Visitor {
   public:
    CFGBuilder(AnalysisResult& result, const std::string& sourceName)
        : result_(result), sourceName_(sourceName) {}

    void visit(const Program& program) override {
        for (const auto& function : program.functions) function->accept(*this);
    }

    void visit(const Function& function) override {
        if (!function.body) return;
        graph_ = {};
        graph_.sourceName = sourceName_;
        graph_.function = &function;
        current_ = graph_.entry = addBlock();
        const auto errorsBefore = result_.errors.size();
        function.body->accept(*this);
        if (result_.errors.size() == errorsBefore)
            result_.functions.push_back(std::move(graph_));
    }

    void visit(const Block& block) override {
        for (const auto& statement : block.statements) {
            if (!current_.has_value()) break;
            statement->accept(*this);
        }
    }

    void visit(const Declaration& declaration) override {
        graph_.blocks[*current_].operations.push_back(&declaration);
    }

    void visit(const Expression& expression) override {
        graph_.blocks[*current_].operations.push_back(&expression);
    }

    void visit(const If& branch) override {
        const auto thenBlock = addBlock();
        const auto afterBlock = addBlock();
        const auto elseBlock =
            branch.elseBody.has_value() ? addBlock() : afterBlock;
        graph_.blocks[*current_].terminator =
            Branch{branch.condition.get(), thenBlock, elseBlock};

        current_ = thenBlock;
        branch.thenBody.accept(*this);
        bool hasContinuation = current_.has_value();
        jumpTo(afterBlock);

        if (branch.elseBody.has_value()) {
            current_ = elseBlock;
            branch.elseBody->accept(*this);
            hasContinuation = hasContinuation || current_.has_value();
            jumpTo(afterBlock);
        } else {
            hasContinuation = true;
        }
        current_ = afterBlock;
        if (!hasContinuation) current_.reset();
    }

    void visit(const Loop& loop) override {
        const auto conditionBlock = addBlock();
        const auto bodyBlock = addBlock();
        const auto afterBlock = addBlock();
        jumpTo(loop.kind == LoopKind::While ? conditionBlock : bodyBlock);

        breakTargets_.push_back(afterBlock);
        current_ = bodyBlock;
        loop.body.accept(*this);
        jumpTo(conditionBlock);
        breakTargets_.pop_back();

        const bool until = loop.kind == LoopKind::DoUntil;
        graph_.blocks[conditionBlock].terminator =
            Branch{loop.condition.get(), until ? afterBlock : bodyBlock,
                   until ? bodyBlock : afterBlock};
        current_ = afterBlock;
    }

    void visit(const Break& statement) override {
        if (breakTargets_.empty()) {
            error(statement, "break outside loop");
            return;
        }
        jumpTo(breakTargets_.back());
        current_.reset();
    }

   private:
    AnalysisResult& result_;
    const std::string& sourceName_;
    FunctionCFG graph_;
    // No value means no fallthrough after break.
    std::optional<BlockId> current_;
    std::vector<BlockId> breakTargets_;

    BlockId addBlock() {
        graph_.blocks.emplace_back();
        return graph_.blocks.size() - 1;
    }

    void jumpTo(BlockId target) {
        if (current_.has_value())
            graph_.blocks[*current_].terminator = Jump{target};
    }

    void error(const Node& node, const std::string& message) {
        result_.errors.push_back({sourceName_, node.location, message});
    }
};

}  // namespace

AnalysisResult analyze(std::vector<SourceFile> files) {
    AnalysisResult result;
    result.files = std::move(files);
    for (const auto& file : result.files) {
        if (!file.tree) {
            result.errors.push_back(
                {file.name, {}, "Missing AST for input file"});
            continue;
        }
        CFGBuilder builder(result, file.name);
        file.tree->accept(builder);
    }
    result.callGraph = buildCallGraph(result);
    return result;
}

}  // namespace fetor
