#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "session.h"

namespace fetor::inspect {
struct Breakpoint {
    std::uint32_t id, address;
    bool enabled;
};
struct DisassembledInstruction {
    std::uint32_t address;
    std::string text;
};
struct Stop {
    std::optional<std::uint32_t> address;
    std::string signal;
};
class MachineView {
   public:
    using Request = std::function<mi::Record(const std::string&)>;
    explicit MachineView(Request request) : request_(std::move(request)) {}
    std::map<std::string, std::uint64_t> registers();
    std::vector<unsigned char> memory(const std::string& bank,
                                      std::uint32_t address,
                                      std::uint32_t bytes);
    static std::uint64_t integer(const std::string& value);
    static std::string address(std::uint64_t value);
    static std::uint64_t bigEndian(const std::vector<unsigned char>& bytes,
                                   std::size_t offset, unsigned size);

   private:
    Request request_;
    std::vector<std::string> registerNames_;
};

class Machine : public MachineView {
   public:
    explicit Machine(Session& session)
        : MachineView([&session](const auto& command) {
              return session.request(command);
          }),
          session_(session) {}
    std::vector<DisassembledInstruction> disassemble(std::uint32_t address,
                                                     std::uint32_t bytes);
    std::vector<Breakpoint> breakpoints();
    std::uint32_t addBreakpoint(std::uint32_t address);
    void removeBreakpoint(std::uint32_t id);
    void setBreakpointEnabled(std::uint32_t id, bool enabled);
    void run() { session_.request("-exec-run", true); }
    void step() { session_.request("-exec-next-instruction", true); }
    void resume() { session_.request("-exec-continue", true); }
    void interrupt() { session_.request("-exec-interrupt", true); }
    bool finished() const { return session_.finished(); }
    bool started() const { return session_.started(); }
    bool running() const { return session_.running(); }
    std::optional<Stop> stop() const;
    bool trapped() const;

   private:
    Session& session_;
};
}  // namespace fetor::inspect
