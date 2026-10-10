#pragma once

#include <set>

#include "fetor/op.h"

namespace fetor::detail {

// Converts AST expressions and declarations into owned operation trees.
class OpBuilder {
   public:
    explicit OpBuilder(const Function& function);
    std::unique_ptr<Op> build(const Declaration& declaration) const;
    std::unique_ptr<Op> build(const Expression& expression) const;

   private:
    std::set<std::string> locals_;
};

}  // namespace fetor::detail
