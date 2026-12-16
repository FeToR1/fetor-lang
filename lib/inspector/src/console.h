#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iosfwd>
#include <string>

namespace fetor::inspect {

std::uint32_t parseConsoleNumber(const std::string& text);
class Session;
class DebugInfo;
inline constexpr std::size_t defaultStepLimit = 10000;
void console(Session& session, std::istream& input, std::ostream& output,
             bool prompt, const DebugInfo* debug = nullptr,
             std::filesystem::path root = {},
             std::size_t stepLimit = defaultStepLimit);
}  // namespace fetor::inspect
