#include "source_debugger.h"

#include <algorithm>
#include <fstream>
#include <map>
#include <ostream>
#include <set>

namespace fetor::inspect {
namespace {
std::string normalized(std::string text) {
    std::replace(text.begin(), text.end(), '\\', '/');
    return std::filesystem::u8path(text).lexically_normal().generic_u8string();
}
bool sameFile(const std::string& recorded, const std::string& requested,
              const std::filesystem::path& root) {
    const auto absolute = [&](const std::string& text) {
        auto path = std::filesystem::u8path(normalized(text));
        return (path.is_absolute() ? path : root / path).lexically_normal();
    };
    return absolute(recorded) == absolute(requested);
}
class TemporaryBreakpoints {
   public:
    TemporaryBreakpoints(Machine& machine, std::vector<Breakpoint> original)
        : machine_(machine), original_(std::move(original)) {}
    ~TemporaryBreakpoints() {
        if (machine_.finished()) return;
        try {
            std::vector<std::uint32_t> ids;
            for (const auto& point : machine_.breakpoints())
                if (created_.count(point.address)) ids.push_back(point.id);
            std::sort(ids.rbegin(), ids.rend());
            for (const auto id : ids) machine_.removeBreakpoint(id);
            for (const auto& point : machine_.breakpoints())
                if (reenabled_.count(point.address))
                    machine_.setBreakpointEnabled(point.id, false);
        } catch (...) {
        }
    }
    void add(std::uint32_t address) {
        if (!addresses_.insert(address).second) return;
        const auto existing = std::find_if(
            original_.begin(), original_.end(),
            [&](const auto& point) { return point.address == address; });
        if (existing == original_.end()) {
            machine_.addBreakpoint(address);
            created_.insert(address);
        } else if (!existing->enabled) {
            for (const auto& point : machine_.breakpoints())
                if (point.address == address) {
                    machine_.setBreakpointEnabled(point.id, true);
                    reenabled_.insert(address);
                    break;
                }
        }
    }

   private:
    Machine& machine_;
    std::vector<Breakpoint> original_;
    std::set<std::uint32_t> created_, reenabled_;
    std::set<std::uint32_t> addresses_;
};
std::set<std::uint32_t> userAddresses(const std::vector<Breakpoint>& points) {
    std::set<std::uint32_t> result;
    for (const auto& point : points)
        if (point.enabled) result.insert(point.address);
    return result;
}
bool executable(const DebugInfo& info, const DebugFunction& function,
                std::size_t expression) {
    return std::any_of(info.instructions.begin(), info.instructions.end(),
                       [&](const auto& instruction) {
                           return function.entry <= instruction.begin &&
                                  instruction.begin < function.end &&
                                  instruction.expression &&
                                  *instruction.expression == expression;
                       });
}
}  // namespace

Frame SourceDebugger::current() {
    const auto registers = machine_.registers();
    Frame result;
    result.pc = static_cast<std::uint32_t>(registers.at("PC"));
    result.fp = static_cast<std::uint32_t>(registers.at("FP"));
    // readline can consume one byte without advancing PC. ILEN is its
    // restart state; this is still the same unfinished source operation.
    const auto pending = registers.find("ILEN");
    result.instructionPending =
        pending != registers.end() && pending->second != 0;
    result.function = info_.functionAt(result.pc);
    result.instruction = info_.instructionAt(result.pc);
    return result;
}

void SourceDebugger::where(std::ostream& output, unsigned radius) {
    if (machine_.finished()) {
        output << "Program finished.\n";
        return;
    }
    const auto frame = current();
    if (!frame.instruction || !frame.instruction->source.line) {
        output << "No source position at " << Machine::address(frame.pc)
               << ".\n";
        return;
    }
    const auto& source = frame.instruction->source;
    output << source.file << ':' << source.line << " in "
           << (frame.function ? frame.function->name : "<startup>") << '\n';
    auto path = std::filesystem::u8path(normalized(source.file));
    if (path.is_relative()) path = root_ / path;
    std::ifstream input(path);
    if (!input) {
        output << "Source file unavailable; use --source-root.\n";
        return;
    }
    std::string text;
    std::uint32_t line = 0;
    while (line < source.line + radius && std::getline(input, text)) {
        ++line;
        if (line + radius >= source.line)
            output << (line == source.line ? "> " : "  ") << line << " | "
                   << text << '\n';
    }
}

std::pair<std::string, std::uint32_t> SourceDebugger::location(
    const std::string& value) {
    const auto colon = value.rfind(':');
    const auto number = Machine::integer(
        colon == std::string::npos ? value : value.substr(colon + 1));
    if (!number || number > 0xffffffff)
        throw CommandError("Expected a source line number");
    if (colon != std::string::npos)
        return {value.substr(0, colon), static_cast<std::uint32_t>(number)};
    const auto frame = current();
    const auto file =
        frame.function
            ? frame.function->source.file
            : (info_.functions.empty() ? "" : info_.functions[0].source.file);
    return {file, static_cast<std::uint32_t>(number)};
}

std::vector<std::uint32_t> SourceDebugger::lineAddresses(
    const std::string& file, std::uint32_t line) const {
    std::set<std::uint32_t> result;
    for (const auto& function : info_.functions)
        for (std::size_t id = 0; id < function.expressions.size(); ++id) {
            const auto& expression = function.expressions[id];
            if (!executable(info_, function, id)) continue;
            if (sameFile(expression.source.file, file, root_) &&
                expression.source.line == line) {
                result.insert(expression.entry);
                continue;
            }
            for (const auto& instruction : info_.instructions)
                if (function.entry <= instruction.begin &&
                    instruction.begin < function.end &&
                    instruction.expression == id &&
                    instruction.source.line == line &&
                    sameFile(instruction.source.file, file, root_)) {
                    result.insert(instruction.begin);
                    break;
                }
        }
    if (result.empty())
        throw CommandError("No executable code at " + file + ':' +
                           std::to_string(line));
    return {result.begin(), result.end()};
}

void SourceDebugger::start() {
    const auto main = std::find_if(
        info_.functions.begin(), info_.functions.end(),
        [](const auto& function) { return function.name == "main"; });
    if (main == info_.functions.end())
        throw CommandError("No main function in debug information");
    const auto frame = machine_.started() ? current() : Frame{};
    const auto& target = frame.function ? *frame.function : *main;
    auto address = target.entry;
    for (std::size_t id = 0; id < target.expressions.size(); ++id)
        if (executable(info_, target, id)) {
            address = target.expressions[id].entry;
            break;
        }
    TemporaryBreakpoints temporary(machine_, machine_.breakpoints());
    temporary.add(address);
    if (machine_.started()) {
        machine_.step();
        if (machine_.finished() || current().pc == address) return;
        machine_.resume();
    } else
        machine_.run();
}

std::vector<Frame> SourceDebugger::frames() {
    std::vector<Frame> result;
    auto frame = current();
    std::set<std::uint32_t> seen;
    while (frame.function) {
        result.push_back(frame);
        if (frame.fp < 8 || !seen.insert(frame.fp).second)
            throw CommandError("Invalid frame chain");
        const auto header = machine_.memory("Data", frame.fp - 8, 8);
        const auto previous =
            static_cast<std::uint32_t>(Machine::bigEndian(header, 0, 4));
        const auto pc =
            static_cast<std::uint32_t>(Machine::bigEndian(header, 4, 4));
        if (!previous) break;
        if (previous >= frame.fp) throw CommandError("Invalid caller frame");
        frame = {info_.functionAt(pc), info_.instructionAt(pc), pc, previous};
    }
    std::reverse(result.begin(), result.end());
    return result;
}

void SourceDebugger::next() {
    if (!machine_.started()) {
        start();
        return;
    }
    const auto original = current();
    if (!original.function || !original.instruction ||
        !original.instruction->expression) {
        start();
        return;
    }
    const auto id = *original.instruction->expression;
    const auto entry = original.function->expressions.at(id).entry;
    const auto points = machine_.breakpoints();
    const auto existing = userAddresses(points);
    TemporaryBreakpoints temporary(machine_, points);
    for (std::size_t group = 0; group < original.function->expressions.size();
         ++group)
        if (executable(info_, *original.function, group))
            temporary.add(original.function->expressions[group].entry);
    if (original.fp >= 8) {
        const auto header = machine_.memory("Data", original.fp - 8, 8);
        const auto caller =
            static_cast<std::uint32_t>(Machine::bigEndian(header, 4, 4));
        if (info_.functionAt(caller)) temporary.add(caller);
    }
    for (std::size_t step = 0; step < stepLimit_; ++step) {
        machine_.step();
        if (machine_.finished() || !machine_.trapped()) return;
        auto frame = current();
        const auto completed = [&](const Frame& point) {
            return point.fp < original.fp ||
                   (point.fp == original.fp &&
                    (point.function != original.function ||
                     !point.instruction ||
                     point.instruction->expression != id ||
                     (point.pc == entry && !point.instructionPending)));
        };
        if (completed(frame) ||
            (existing.count(frame.pc) && !frame.instructionPending))
            return;
        machine_.resume();
        if (machine_.finished() || !machine_.trapped()) return;
        frame = current();
        if (completed(frame) ||
            (existing.count(frame.pc) && !frame.instructionPending))
            return;
    }
    throw CommandError("Source step limit reached; increase --step-limit");
}

void SourceDebugger::stepIn() {
    if (!machine_.started()) return start();
    const auto original = current();
    for (std::size_t step = 0; step < stepLimit_; ++step) {
        machine_.step();
        if (machine_.finished() || !machine_.trapped()) return;
        const auto frame = current();
        if (frame.instructionPending) continue;
        if (!frame.instruction || !frame.instruction->expression) continue;
        const auto entry =
            frame.function->expressions.at(*frame.instruction->expression)
                .entry;
        if (frame.fp != original.fp || frame.function != original.function ||
            !original.instruction ||
            frame.instruction->expression != original.instruction->expression ||
            frame.pc == entry)
            return;
    }
    throw CommandError("Source step limit reached; increase --step-limit");
}

void SourceDebugger::stepOut() {
    const auto frame = current();
    if (frame.fp < 8) throw CommandError("No current source frame");
    const auto header = machine_.memory("Data", frame.fp - 8, 8);
    const auto caller =
        static_cast<std::uint32_t>(Machine::bigEndian(header, 4, 4));
    TemporaryBreakpoints temporary(machine_, machine_.breakpoints());
    if (Machine::bigEndian(header, 0, 4)) temporary.add(caller);
    machine_.resume();
}

bool SourceDebugger::execute(const std::vector<std::string>& words,
                             std::ostream& output) {
    const auto& command = words[0];
    if (command != "start" && command != "next" && command != "n" &&
        command != "where" && command != "breakline" &&
        command != "deleteline" && command != "bt" && command != "locals" &&
        command != "args" && command != "print")
        return false;
    const auto count = [&](std::size_t expected) {
        if (words.size() != expected)
            throw CommandError("Wrong argument count; use help");
    };
    if (machine_.running())
        throw CommandError("Program is running; use interrupt");
    if (command == "start" || command == "next" || command == "n") {
        if (command == "start" && machine_.started())
            throw CommandError("Program already started; use next");
        count(1);
        if (command == "start")
            start();
        else
            next();
        where(output, 0);
    } else if (command == "where") {
        if (words.size() > 2)
            throw CommandError("Usage: where [context-lines]");
        const auto radius = words.size() == 2 ? Machine::integer(words[1]) : 2;
        if (radius > 100)
            throw CommandError("Context must be between 0 and 100 lines");
        where(output, static_cast<unsigned>(radius));
    } else if (command == "breakline" || command == "deleteline") {
        count(2);
        const auto [file, line] = location(words[1]);
        const auto addresses = lineAddresses(file, line);
        const auto points = machine_.breakpoints();
        if (command == "breakline") {
            for (const auto address : addresses) {
                const auto points = machine_.breakpoints();
                const auto existing = std::find_if(
                    points.begin(), points.end(), [&](const auto& point) {
                        return point.address == address;
                    });
                const auto id = existing == points.end()
                                    ? machine_.addBreakpoint(address)
                                    : existing->id;
                if (existing != points.end() && !existing->enabled)
                    machine_.setBreakpointEnabled(id, true);
                output << "Breakpoint " << id << " at " << file << ':' << line
                       << " (" << Machine::address(address) << ").\n";
            }
        } else {
            std::vector<std::uint32_t> ids;
            for (const auto& point : points)
                if (std::find(addresses.begin(), addresses.end(),
                              point.address) != addresses.end())
                    ids.push_back(point.id);
            std::sort(ids.rbegin(), ids.rend());
            for (const auto id : ids) machine_.removeBreakpoint(id);
            output << "Removed " << ids.size() << " breakpoint(s).\n";
        }
    } else if (command == "locals" || command == "args" || command == "print") {
        count(command == "print" ? 2 : 1);
        variables(output, command == "args",
                  command == "print" ? words[1] : "");
    } else if (command == "bt") {
        count(1);
        const auto stack = frames();
        for (std::size_t i = 0; i < stack.size(); ++i) {
            output << '#' << i << ' ' << stack[i].function->name << '(';
            const auto& arguments = stack[i].function->parameters;
            for (std::size_t j = 0; j < arguments.size(); ++j) {
                if (j) output << ", ";
                output << arguments[j].name << " as "
                       << arguments[j].type.name();
            }
            output << ")\n";
        }
        if (stack.empty()) output << "<startup>\n";
    } else
        return false;
    return true;
}
}  // namespace fetor::inspect
