#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "session.h"

namespace fetor::inspect {
struct Breakpoint {
    std::uint32_t id, address;
    bool enabled;
};
class Machine {
   public:
    explicit Machine(Session& session) : session_(session) {}
    std::map<std::string, std::uint64_t> registers();
    std::vector<unsigned char> memory(const std::string& bank,
                                      std::uint32_t address,
                                      std::uint32_t bytes);
    std::vector<Breakpoint> breakpoints();
    std::uint32_t addBreakpoint(std::uint32_t address);
    void removeBreakpoint(std::uint32_t id);
    void setBreakpointEnabled(std::uint32_t id, bool enabled);
    void run() { session_.request("-exec-run", true); }
    void step() { session_.request("-exec-next-instruction", true); }
    void resume() { session_.request("-exec-continue", true); }
    bool finished() const { return session_.finished(); }
    bool started() const { return session_.started(); }
    bool running() const { return session_.running(); }
    bool trapped() const;
    static std::uint64_t integer(const std::string& value);
    static std::string address(std::uint32_t value);
    static std::uint64_t bigEndian(const std::vector<unsigned char>& bytes,
                                   std::size_t offset, unsigned size);

   private:
    Session& session_;
    std::vector<std::string> registerNames_;
};
}  // namespace fetor::inspect
