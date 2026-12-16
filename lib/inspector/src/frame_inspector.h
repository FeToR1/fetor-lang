#pragma once

#include <optional>
#include <set>

#include "debug_info.h"
#include "machine.h"

namespace fetor::inspect {
struct Frame {
    const DebugFunction* function = nullptr;
    const DebugInstruction* instruction = nullptr;
    std::uint32_t pc = 0, fp = 0;
};

struct Binding {
    const DebugVariable* variable;
    bool argument;
};

class FrameInspector {
   public:
    FrameInspector(MachineView& machine, const DebugInfo& info)
        : memory_(machine), debug_(info) {}
    Frame current();
    std::vector<Frame> frames();  // Current frame first.
    std::optional<std::uint32_t> returnAddress(const Frame& frame);
    std::vector<Binding> visible(const Frame& frame) const;
    std::string read(const Frame& frame, Binding binding);

   private:
    struct FrameLink {
        std::uint32_t previous;
        std::uint32_t returnAddress;
    };
    std::optional<FrameLink> readFrameLink(const Frame& frame);

    // The caller owns the transport view and decoded metadata.
    MachineView& memory_;
    const DebugInfo& debug_;
    std::set<std::uint32_t> activeObjects_;
    std::string object(std::uint64_t word, std::size_t& budget);
    std::string value(const DebugType& type, std::uint64_t word,
                      std::size_t& budget);
};
}  // namespace fetor::inspect
