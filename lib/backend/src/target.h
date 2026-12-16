#pragma once

#include "fetor/ir.h"
#include "fetor/op.h"

namespace fetor::backend {

// Adapts checked language values and operators to the current VM.
vm::ConstantValue literalValue(const LiteralOp& literal);
std::string stringDataLabel(const std::string& constantName);
vm::IntegerFormat integerFormat(const Type& type);
std::uint64_t typeDescriptor(const Type& type);
vm::Comparison comparison(BinaryOperator operation, const Type& type);
vm::Arithmetic arithmetic(BinaryOperator operation, const Type& type);

}  // namespace fetor::backend
