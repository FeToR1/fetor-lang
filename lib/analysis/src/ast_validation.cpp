#include "ast_validation.h"

namespace fetor::detail {
namespace {

class AstValidator : public Visitor {
   public:
    AstValidator(const std::string& source, std::vector<AnalysisError>& errors)
        : source_(source), errors_(errors) {}

    void visit(const Program& program) override {
        for (const auto& function : program.functions)
            check(function.get(), program.location);
        for (const auto& type : program.classes) {
            for (const auto& method : type.methods)
                check(method.function.get(), type.location);
            for (const auto& constructor : type.constructors) {
                if (constructor.baseCall) constructor.baseCall->accept(*this);
                constructor.body.accept(*this);
            }
        }
    }

    void visit(const Function& function) override {
        if (function.body) function.body->accept(*this);
    }

    void visit(const Block& block) override {
        for (const auto& statement : block.statements)
            check(statement.get(), block.location);
    }

    void visit(const Declaration&) override {}
    void visit(const Break&) override {}

    void visit(const If& branch) override {
        branch.condition->accept(*this);
        branch.thenBody.accept(*this);
        if (branch.elseBody) branch.elseBody->accept(*this);
    }

    void visit(const Loop& loop) override {
        loop.condition->accept(*this);
        loop.body.accept(*this);
    }

    void visit(const Result& result) override { result.value->accept(*this); }

    void visit(const Expression& expression) override {
        forEachOperandPointer(expression, [&](const Expression* child) {
            check(child, expression.location);
        });
    }

   private:
    const std::string& source_;
    std::vector<AnalysisError>& errors_;

    void check(const Node* node, SourceLocation parent) {
        if (node)
            node->accept(*this);
        else
            errors_.push_back({source_, parent, "Missing child in AST"});
    }
};

}  // namespace

bool validateAst(const SourceFile& file, std::vector<AnalysisError>& errors) {
    const auto previous = errors.size();
    AstValidator validator(file.name, errors);
    file.tree->accept(validator);
    return errors.size() == previous;
}

}  // namespace fetor::detail
