#include "machine.h"

#include <algorithm>
#include <sstream>

namespace fetor::inspect {
namespace {
const mi::Value& field(const mi::Value& value, const std::string& key) {
    const auto* found = value.find(key);
    if (!found) throw std::runtime_error("Debugger reply is missing " + key);
    return *found;
}
unsigned digit(char value) {
    if (value >= '0' && value <= '9') return value - '0';
    if (value >= 'a' && value <= 'f') return value - 'a' + 10;
    if (value >= 'A' && value <= 'F') return value - 'A' + 10;
    throw std::runtime_error("Invalid hexadecimal memory reply");
}
}  // namespace

std::uint64_t Machine::integer(const std::string& value) {
    if (value.empty() || value[0] == '-' || value[0] == '+')
        throw std::invalid_argument("Expected a non-negative number");
    std::size_t end = 0;
    const auto result = std::stoull(
        value, &end,
        value.rfind("0x", 0) == 0 || value.rfind("0X", 0) == 0 ? 16 : 10);
    if (end != value.size())
        throw std::invalid_argument("Invalid number: " + value);
    return result;
}
std::string Machine::address(std::uint32_t value) {
    std::ostringstream output;
    output << "0x" << std::hex << value;
    return output.str();
}
std::uint64_t Machine::bigEndian(const std::vector<unsigned char>& bytes,
                                 std::size_t offset, unsigned size) {
    if (offset > bytes.size() || size > bytes.size() - offset || size > 8)
        throw CommandError("Truncated VM value");
    std::uint64_t result = 0;
    for (unsigned i = 0; i < size; ++i)
        result = (result << 8) | bytes[offset + i];
    return result;
}
std::map<std::string, std::uint64_t> Machine::registers() {
    if (registerNames_.empty()) {
        const auto reply = session_.request("-data-list-register-names");
        for (const auto& name : field(reply.value, "register-names").children)
            registerNames_.push_back(name.text);
    }
    const auto reply = session_.request("-data-list-register-values x");
    std::map<std::string, std::uint64_t> result;
    for (const auto& value : field(reply.value, "register-values").children) {
        const auto id = integer(value.get("number"));
        if (id < registerNames_.size())
            result[registerNames_[id]] = integer(value.get("value"));
    }
    if (!result.count("PC") || !result.count("FP"))
        throw CommandError("VM did not report PC and FP");
    return result;
}
std::vector<unsigned char> Machine::memory(const std::string& bank,
                                           std::uint32_t address,
                                           std::uint32_t bytes) {
    constexpr std::uint32_t bankSize = 65536;
    if (address > bankSize || bytes > bankSize - address)
        throw CommandError("Value is outside the " + bank + " bank");
    if (!bytes) return {};
    const auto reply = session_.request(
        "-data-read-memory-bytes -bank " + mi::quote(bank) + " " +
        Machine::address(address) + " " + std::to_string(bytes));
    std::vector<unsigned char> result(bytes);
    std::vector<bool> read(bytes, false);
    for (const auto& block : field(reply.value, "memory").children) {
        const auto begin = integer(block.get("begin"));
        const auto contents = block.get("contents");
        if (contents.size() % 2 || begin < address || begin > address + bytes ||
            contents.size() / 2 > address + bytes - begin)
            throw CommandError("Invalid memory range in VM reply");
        for (std::size_t i = 0; i < contents.size(); i += 2) {
            const auto index =
                static_cast<std::size_t>(begin - address) + i / 2;
            result[index] = static_cast<unsigned char>(digit(contents[i]) * 16 +
                                                       digit(contents[i + 1]));
            read[index] = true;
        }
    }
    if (std::find(read.begin(), read.end(), false) != read.end())
        throw CommandError("Memory is not fully readable");
    return result;
}
std::vector<Breakpoint> Machine::breakpoints() {
    const auto reply = session_.request("-break-list");
    std::vector<Breakpoint> result;
    for (const auto& point :
         field(field(reply.value, "BreakpointTable"), "body").children)
        result.push_back(
            {static_cast<std::uint32_t>(integer(point.get("number"))),
             static_cast<std::uint32_t>(integer(point.get("addr"))),
             point.get("enabled") == "y"});
    return result;
}
std::uint32_t Machine::addBreakpoint(std::uint32_t address) {
    session_.request("-break-insert " + Machine::address(address));
    // The VM sorts its table by address, so inserting a point can renumber
    // existing points. Read the current table instead of caching indices.
    const auto points = breakpoints();
    for (auto point = points.rbegin(); point != points.rend(); ++point)
        if (point->address == address) return point->id;
    throw CommandError("VM did not report the inserted breakpoint");
}
void Machine::removeBreakpoint(std::uint32_t id) {
    session_.request("-break-delete " + std::to_string(id));
}
void Machine::setBreakpointEnabled(std::uint32_t id, bool enabled) {
    session_.request(std::string(enabled ? "-break-enable " : "-break-disable ") +
                     std::to_string(id));
}
bool Machine::trapped() const {
    if (!session_.stop()) return false;
    const auto signal = session_.stop()->value.get("signal-name");
    return signal.empty() || signal == "SIGTRAP";
}
}  // namespace fetor::inspect
