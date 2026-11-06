#pragma once

#include <filesystem>
#include <iosfwd>
#include <vector>

#include "debug_info.h"
#include "machine.h"

namespace fetor::inspect {
struct Frame {
    const DebugFunction* function = nullptr;
    const DebugInstruction* instruction = nullptr;
    std::uint32_t pc = 0, fp = 0;
    bool instructionPending = false;
};
struct InspectedVariable {
    const DebugVariable* variable;
    std::optional<std::uint64_t> word;
    std::optional<std::uint32_t> address;
    std::string error;
};
struct ArrayView {
    std::vector<std::uint32_t> shape;
    std::uint32_t data, total;
};
struct ValueLocation {
    DebugType type;
    std::uint64_t word = 0;
    std::optional<ArrayView> array;
};
struct ValueChild {
    std::string name;
    ValueLocation location;
    std::uint32_t address;
};
class SourceDebugger {
   public:
    SourceDebugger(Machine& machine, const DebugInfo& info,
                   std::filesystem::path root, std::size_t stepLimit = 10000)
        : machine_(machine),
          info_(info),
          root_(std::move(root)),
          stepLimit_(stepLimit) {}
    bool execute(const std::vector<std::string>& words, std::ostream& output);
    void where(std::ostream& output, unsigned radius = 2);
    Frame current();
    std::vector<Frame> frames();
    void start();
    void next();
    void stepIn();
    void stepOut();
    std::vector<std::uint32_t> lineAddresses(const std::string& file,
                                             std::uint32_t line) const;
    std::vector<InspectedVariable> inspectVariables(const Frame& frame,
                                                    bool parameters);
    ArrayView arrayView(const ValueLocation& location);
    std::string formatValue(const ValueLocation& location);
    std::vector<ValueChild> children(const ValueLocation& location,
                                     std::uint32_t start, std::uint32_t count);

   private:
    Machine& machine_;
    const DebugInfo& info_;
    std::filesystem::path root_;
    std::size_t stepLimit_;
    std::pair<std::string, std::uint32_t> location(const std::string& value);
    void variables(std::ostream& output, bool parameters,
                   const std::string& name = "");
    std::string value(const DebugType& type, std::uint64_t word,
                      std::size_t& budget);
    std::string value(const ValueLocation& location, std::size_t& budget);
};
}  // namespace fetor::inspect
