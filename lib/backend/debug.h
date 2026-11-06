#pragma once

#include <cstddef>
#include <iosfwd>
#include <string>

namespace fetor::vm {
struct Program;

namespace detail {
inline std::string instructionLabel(std::size_t index) {
    return "__fetor_pc_" + std::to_string(index);
}

void writeDebugSection(const Program& program, std::ostream& output);
}  // namespace detail
}  // namespace fetor::vm
