#pragma once

#include <filesystem>
#include <memory>
#include <ostream>

#include "debug_info.h"
#include "session.h"

namespace fetor::inspect {
// Output is JSON lines; input is one command per line with std::quoted strings.
// Keeping this separate from console output lets editors consume typed data.
std::string jsonString(const std::string& text);
class IdeOutput : public std::ostream {
   public:
    explicit IdeOutput(std::ostream& destination);
    ~IdeOutput();

   private:
    class Buffer;
    std::unique_ptr<Buffer> buffer_;
};
void ide(Session& session, std::istream& input, std::ostream& output,
         const DebugInfo& info, const std::filesystem::path& root,
         std::size_t stepLimit = 10000);
}  // namespace fetor::inspect
