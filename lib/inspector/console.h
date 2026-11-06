#pragma once

#include <filesystem>
#include <iosfwd>

namespace fetor::inspect {
class Session;
struct DebugInfo;
void console(Session& session, std::istream& input, std::ostream& output,
             bool prompt, const DebugInfo* debug = nullptr,
             std::filesystem::path root = {}, std::size_t stepLimit = 10000);
}  // namespace fetor::inspect
