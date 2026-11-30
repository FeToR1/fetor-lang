#pragma once

#include <iosfwd>

namespace fetor::vm {
struct Program;

namespace detail {
void writeDebugSection(const Program& program, std::ostream& output);
}  // namespace detail
}  // namespace fetor::vm
