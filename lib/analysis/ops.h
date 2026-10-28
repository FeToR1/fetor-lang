#pragma once

#include "fetor/op.h"
#include "types.h"

namespace fetor::detail {

// Converts AST expressions and declarations into owned operation trees.
class OpBuilder {
   public:
    explicit OpBuilder(const ExpressionTypes& types) : types_(types) {}
    std::unique_ptr<Op> build(const Declaration& declaration) const;
    std::unique_ptr<Op> build(const Expression& expression) const;

   private:
    const ExpressionTypes& types_;
};

}  // namespace fetor::detail
