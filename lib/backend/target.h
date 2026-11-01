#pragma once

#include <optional>
#include <string>

#include "fetor/image.h"
#include "fetor/op.h"

namespace fetor::backend {

// Adapts checked language values and operators to the current VM.
vm::ConstantValue literalValue(const Op& operation, const std::string& source);
std::optional<bool> booleanLiteral(const Op& operation);
vm::InputFormat inputFormat(const Type& type);
vm::IntegerFormat integerFormat(const Type& type);
vm::OutputFormat outputFormat(const Type& type);
vm::Comparison comparison(BinaryOperator operation, const Type& type);
vm::Arithmetic arithmetic(BinaryOperator operation, const Type& type);

}  // namespace fetor::backend
