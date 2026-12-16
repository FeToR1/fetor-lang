#pragma once

#include <filesystem>
#include <iosfwd>
#include <vector>

#include "frame_inspector.h"

namespace fetor::inspect {
class SourceDebugger {
   public:
    SourceDebugger(Machine& machine, const DebugInfo& info,
                   std::filesystem::path root, std::size_t stepLimit)
        : machine_(machine),
          info_(info),
          frames_(machine, info),
          root_(std::move(root)),
          stepLimit_(stepLimit) {}
    bool execute(const std::vector<std::string>& words, std::ostream& output);
    void where(std::ostream& output, unsigned radius = 2);

   private:
    Machine& machine_;
    const DebugInfo& info_;
    FrameInspector frames_;
    std::filesystem::path root_;
    std::size_t stepLimit_;
    void start();
    void next();
    std::pair<std::string, std::uint32_t> location(const std::string& value);
    std::vector<std::uint32_t> lineAddresses(const std::string& file,
                                             std::uint32_t line) const;
    void variables(std::ostream& output, bool parameters,
                   const std::string& name = "");
};
}  // namespace fetor::inspect
