#pragma once

#include "fetor/op.h"
#include "types.h"

namespace fetor::detail {

// Converts AST expressions and declarations into owned operation trees.
class OpBuilder {
   public:
    OpBuilder(const ExpressionTypes& types,
              const DeclarationBindings& declarations)
        : types_(types), declarations_(declarations) {}
    std::unique_ptr<Op> build(const Declaration& declaration) const;
    std::unique_ptr<Op> build(const Expression& expression) const;

   private:
    const ExpressionTypes& types_;
    const DeclarationBindings& declarations_;
};

}  // namespace fetor::detail
