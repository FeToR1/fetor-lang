#include "console.h"

#include <cstdint>
#include <iomanip>
#include <istream>
#include <limits>
#include <ostream>
#include <sstream>

#include "session.h"
#include "source_debugger.h"

namespace fetor::inspect {
namespace {
std::uint32_t number(const std::string& text) {
    if (text.empty() || text[0] == '-' || text[0] == '+')
        throw std::invalid_argument("Expected a non-negative number");
    const bool hex = text.rfind("0x", 0) == 0 || text.rfind("0X", 0) == 0;
    std::size_t end = 0;
    try {
        const auto value = std::stoull(text, &end, hex ? 16 : 10);
        if (end != text.size() ||
            value > std::numeric_limits<std::uint32_t>::max())
            throw std::invalid_argument("Expected a 32-bit address or count");
        return static_cast<std::uint32_t>(value);
    } catch (const std::out_of_range&) {
        throw std::invalid_argument("Number exceeds 32 bits");
    } catch (const std::invalid_argument&) {
        throw std::invalid_argument(
            "Expected a decimal or hexadecimal 32-bit number");
    }
}

std::string address(std::uint32_t value) {
    std::ostringstream result;
    result << "0x" << std::hex << value;
    return result.str();
}

const mi::Value& field(const mi::Value& value, const std::string& key) {
    const auto* found = value.find(key);
    if (!found) throw std::runtime_error("Debugger reply is missing " + key);
    return *found;
}

void stopped(const Session& session, std::ostream& output) {
    if (session.finished()) {
        output << "Program finished.\n";
    } else if (session.stop()) {
        const auto& value = session.stop()->value;
        const auto* frame = value.find("frame");
        output << "Stopped";
        if (frame) output << " at " << frame->get("addr");
        const auto signal = value.get("signal-name");
        if (!signal.empty() && signal != "SIGTRAP")
            output << " (" << signal << ')';
        output << ".\n";
    }
}

void help(std::ostream& output) {
    output
        << "run                     start the program\n"
           "step                    execute one machine instruction\n"
           "continue                run until a breakpoint or program exit\n"
           "interrupt               stop a running program after a timeout\n"
           "regs                    show registers\n"
           "mem BANK ADDRESS BYTES  read memory (Code, Constants or Data)\n"
           "disasm ADDRESS BYTES    show machine instructions\n"
           "break ADDRESS           set an instruction breakpoint\n"
           "breaks                  list breakpoints\n"
           "delete ID               remove a breakpoint\n"
           "enable ID / disable ID  enable or disable a breakpoint\n"
           "help / quit             show commands or close the debugger\n"
           "start                   stop at the first source expression\n"
           "next / n                execute one source expression\n"
           "where [LINES]           show current source and context\n"
           "breakline [FILE:]LINE   set source breakpoints\n"
           "deleteline [FILE:]LINE  remove source breakpoints\n"
           "bt                      show callers from main to the current "
           "function\n"
           "locals / args           show local variables or function "
           "arguments\n"
           "print NAME              show a visible variable, including arrays\n"
           "Numbers may be decimal or hexadecimal (0x...).\n";
}

bool execute(Session& session, const std::vector<std::string>& words,
             std::ostream& output, SourceDebugger* source) {
    const auto& command = words[0];
    const auto count = [&](std::size_t expected) {
        if (words.size() != expected)
            throw std::invalid_argument("Wrong argument count; use help");
    };
    if (command == "quit" || command == "q") {
        count(1);
        return false;
    }
    if (source && source->execute(words, output)) return true;
    if (command == "help") {
        count(1);
        help(output);
    } else if (command == "run" || command == "step" || command == "s" ||
               command == "continue" || command == "c" ||
               command == "interrupt") {
        count(1);
        if (!session.started() && command != "run" && command != "interrupt")
            throw CommandError(
                "Run to a breakpoint first; use break 0, run, then step");
        if (command == "interrupt" && !session.running())
            throw CommandError("Program is already stopped");
        if (session.running() && command != "interrupt")
            throw CommandError("Program is still running; use interrupt");
        const auto operation = command == "run" ? "-exec-run"
                               : command == "step" || command == "s"
                                   ? "-exec-next-instruction"
                               : command == "interrupt" ? "-exec-interrupt"
                                                        : "-exec-continue";
        session.request(operation, true);
        stopped(session, output);
        if (source && !session.finished()) source->where(output, 0);
    } else if (command == "regs") {
        count(1);
        const auto names = session.request("-data-list-register-names");
        const auto values = session.request("-data-list-register-values x");
        const auto& list = field(names.value, "register-names").children;
        for (const auto& value :
             field(values.value, "register-values").children) {
            const auto index = number(value.get("number"));
            const auto name =
                index < list.size() ? list[index].text : std::to_string(index);
            if (!name.empty())
                output << name << " = " << value.get("value") << '\n';
        }
    } else if (command == "mem" || command == "disasm") {
        count(command == "mem" ? 4 : 3);
        const auto begin = number(words[words.size() - 2]);
        const auto bytes = number(words.back());
        if (!bytes || bytes > std::numeric_limits<std::uint32_t>::max() - begin)
            throw std::invalid_argument("Invalid memory range");
        if (command == "mem") {
            const auto record = session.request(
                "-data-read-memory-bytes -bank " + mi::quote(words[1]) + " " +
                address(begin) + " " + std::to_string(bytes));
            for (const auto& block : field(record.value, "memory").children) {
                const auto contents = block.get("contents");
                const auto base = number(block.get("begin"));
                for (std::size_t offset = 0; offset < contents.size();
                     offset += 32) {
                    output << address(base +
                                      static_cast<std::uint32_t>(offset / 2))
                           << ":";
                    for (std::size_t i = offset;
                         i + 1 < contents.size() && i < offset + 32; i += 2)
                        output << ' ' << contents.substr(i, 2);
                    output << '\n';
                }
            }
        } else {
            const auto record =
                session.request("-data-disassemble -s " + address(begin) +
                                " -e " + address(begin + bytes) + " -- 0");
            for (const auto& instruction :
                 field(record.value, "asm_insns").children)
                output << instruction.get("address") << "  "
                       << instruction.get("inst") << '\n';
        }
    } else if (command == "break") {
        count(2);
        // The VM expects a numeric expression, without GDB's leading '*'.
        const auto record =
            session.request("-break-insert " + address(number(words[1])));
        const auto& breakpoint = field(record.value, "bkpt");
        output << "Breakpoint " << breakpoint.get("number") << " at "
               << breakpoint.get("addr") << ".\n";
    } else if (command == "breaks") {
        count(1);
        const auto record = session.request("-break-list");
        const auto& rows =
            field(field(record.value, "BreakpointTable"), "body").children;
        if (rows.empty()) output << "No breakpoints.\n";
        for (const auto& breakpoint : rows)
            output << breakpoint.get("number") << "  " << breakpoint.get("addr")
                   << "  "
                   << (breakpoint.get("enabled") == "y" ? "enabled"
                                                        : "disabled")
                   << '\n';
    } else if (command == "delete" || command == "enable" ||
               command == "disable") {
        count(2);
        session.request("-break-" + command + " " +
                        std::to_string(number(words[1])));
        output << "OK.\n";
    } else
        throw std::invalid_argument("Unknown command; use help");
    return true;
}
}  // namespace

void console(Session& session, std::istream& input, std::ostream& output,
             bool prompt, const DebugInfo* debug, std::filesystem::path root,
             std::size_t stepLimit) {
    Machine machine(session);
    std::optional<SourceDebugger> source;
    if (debug)
        source.emplace(machine, *debug,
                       root.empty() ? std::filesystem::current_path() : root,
                       stepLimit);
    if (prompt) output << "Connected. Type help for commands.\n";
    std::string line;
    bool active = true;
    while (active && !session.finished()) {
        if (prompt) output << "fetor> " << std::flush;
        if (!std::getline(input, line)) break;
        if (line.rfind("\xef\xbb\xbf", 0) == 0) line.erase(0, 3);
        std::istringstream parser(line);
        std::vector<std::string> words;
        std::string word;
        while (parser >> std::quoted(word)) words.push_back(word);
        if (words.empty()) continue;
        try {
            active =
                execute(session, words, output, source ? &*source : nullptr);
        } catch (const CommandError& error) {
            output << "Error: " << error.what() << '\n';
        } catch (const std::invalid_argument& error) {
            output << "Error: " << error.what() << '\n';
        } catch (const Timeout& error) {
            output << "Error: " << error.what()
                   << "; use interrupt if the program is running.\n";
        }
    }
    session.close();
}
}  // namespace fetor::inspect
