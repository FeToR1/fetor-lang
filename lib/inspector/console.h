#pragma once

#include <iosfwd>

namespace fetor::inspect {
class Session;
void console(Session& session, std::istream& input, std::ostream& output,
             bool prompt);
}  // namespace fetor::inspect
