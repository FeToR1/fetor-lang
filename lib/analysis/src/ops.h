#pragma once

#include "fetor/op.h"
#include "types.h"

namespace fetor::detail {

// Converts AST expressions into owned operation trees.
class OpBuilder {
   public:
    explicit OpBuilder(const TypeInfo& types) : types_(types) {}
    std::unique_ptr<Op> build(const Expression& expression) const;

   private:
    const TypeInfo& types_;
};

}  // namespace fetor::detail
