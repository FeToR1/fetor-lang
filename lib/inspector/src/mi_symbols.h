#pragma once

#include <iosfwd>

namespace fetor::inspect {
class DebugInfo;
void serveSymbols(const DebugInfo& info, std::istream& input,
                  std::ostream& output);
}  // namespace fetor::inspect
