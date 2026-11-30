#pragma once

#include <cstddef>
#include <filesystem>
#include <iosfwd>

namespace fetor::inspect {
class Session;
struct DebugInfo;
inline constexpr std::size_t defaultStepLimit = 10000;
void console(Session& session, std::istream& input, std::ostream& output,
             bool prompt, const DebugInfo* debug = nullptr,
             std::filesystem::path root = {},
             std::size_t stepLimit = defaultStepLimit);
}  // namespace fetor::inspect
