#include "ide.h"

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <iomanip>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>

#include "source_debugger.h"

namespace fetor::inspect {
std::string jsonString(const std::string& text) {
    std::ostringstream out;
    out << '"';
    for (const unsigned char ch : text) {
        if (ch == '"' || ch == '\\')
            out << '\\' << char(ch);
        else if (ch < 32)
            out << "\\u00" << std::hex << std::setfill('0') << std::setw(2)
                << unsigned(ch) << std::dec;
        else
            out << char(ch);
    }
    out << '"';
    return out.str();
}

class IdeOutput::Buffer : public std::stringbuf {
   public:
    explicit Buffer(std::ostream& output) : output_(output) {}
    int sync() override {
        const auto text = str();
        if (!text.empty())
            output_ << "{\"event\":\"output\",\"output\":" << jsonString(text)
                    << "}\n"
                    << std::flush;
        str("");
        return 0;
    }

   private:
    std::ostream& output_;
};
IdeOutput::IdeOutput(std::ostream& destination)
    : std::ostream(nullptr), buffer_(std::make_unique<Buffer>(destination)) {
    rdbuf(buffer_.get());
}
IdeOutput::~IdeOutput() { flush(); }

namespace {
class Editor {
   public:
    Editor(Session& session, const DebugInfo& info,
           const std::filesystem::path& root, std::size_t stepLimit)
        : session_(session),
          machine_(session),
          source_(machine_, info, root, stepLimit) {}

    std::string execute(const std::vector<std::string>& words) {
        if (words.empty()) throw CommandError("Empty editor command");
        const auto& command = words[0];
        const auto count = [&](std::size_t expected) {
            if (words.size() != expected)
                throw CommandError("Wrong argument count");
        };
        if (command == "quit") {
            session_.close();
            return "null";
        }
        if (command == "run" || command == "start" || command == "next" ||
            command == "stepIn" || command == "stepOut" || command == "step") {
            count(1);
            frames_.clear();
            values_.clear();
            if (command == "start")
                source_.start();
            else if (command == "next")
                source_.next();
            else if (command == "stepIn")
                source_.stepIn();
            else if (command == "stepOut")
                source_.stepOut();
            else if (command == "step")
                machine_.step();
            else if (machine_.started())
                machine_.resume();
            else
                machine_.run();
            return std::string("{\"finished\":") +
                   (machine_.finished() ? "true" : "false") + "}";
        }
        if (machine_.running()) throw CommandError("Program is running");
        if (command == "breakpoints") return breakpoints(words);
        if (command == "memory") {
            count(4);
            if (words[1] != "Data" && words[1] != "Constants" &&
                words[1] != "Code")
                throw CommandError("Unknown memory bank");
            const auto bytes =
                machine_.memory(words[1], number(words[2]), number(words[3]));
            std::ostringstream hex;
            for (const auto byte : bytes)
                hex << std::hex << std::setw(2) << std::setfill('0')
                    << unsigned(byte);
            return jsonString(hex.str());
        }
        if (command == "stack") {
            count(1);
            frames_ = source_.frames();
            std::reverse(frames_.begin(), frames_.end());
            std::string result = "[";
            for (std::size_t i = 0; i < frames_.size(); ++i) {
                if (i) result += ',';
                const auto& frame = frames_[i];
                const auto& function = *frame.function;
                const auto& position = frame.instruction
                                           ? frame.instruction->source
                                           : function.source;
                std::string name = function.name + "(";
                for (const auto& parameter : function.parameters) {
                    if (name.back() != '(') name += ", ";
                    name += parameter.name + " as " + parameter.type.name();
                }
                name += ") as " + function.result.name();
                result += "{\"id\":" + std::to_string(i + 1) +
                          ",\"name\":" + jsonString(name) +
                          ",\"file\":" + jsonString(position.file) +
                          ",\"line\":" + std::to_string(position.line) +
                          ",\"column\":" + std::to_string(position.column + 1) +
                          ",\"pc\":" + jsonString(Machine::address(frame.pc)) +
                          "}";
            }
            return result + ']';
        }
        if (command == "registers") {
            count(1);
            std::string result = "[";
            for (const auto& [name, value] : machine_.registers()) {
                if (result.size() != 1) result += ',';
                std::ostringstream hex;
                hex << "0x" << std::hex << value;
                result += "{\"name\":" + jsonString(name) +
                          ",\"value\":" + jsonString(hex.str()) + "}";
            }
            return result + ']';
        }
        if (command == "variables" || command == "evaluate") {
            count(3);
            const auto frameId = number(words[1]);
            if (!frameId || frameId > frames_.size())
                throw CommandError("Stale frame; request stack first");
            const auto& frame = frames_[frameId - 1];
            if (command == "evaluate") return evaluate(frame, words[2]);
            if (words[2] != "args" && words[2] != "locals")
                throw CommandError("Unknown variable scope");
            std::string result = "[";
            for (const auto& variable :
                 source_.inspectVariables(frame, words[2] == "args")) {
                if (result.size() != 1) result += ',';
                result += describe(variable);
            }
            return result + ']';
        }
        if (command == "children") {
            count(4);
            const auto id = number(words[1]);
            const auto found = values_.find(id);
            if (found == values_.end())
                throw CommandError("Stale array reference");
            std::string result = "[";
            for (const auto& child : source_.children(
                     found->second, number(words[2]), number(words[3]))) {
                if (result.size() != 1) result += ',';
                result += describe(child.name, child.location, child.address);
            }
            return result + ']';
        }
        throw CommandError("Unknown editor command: " + command);
    }

   private:
    Session& session_;
    Machine machine_;
    SourceDebugger source_;
    std::vector<Frame> frames_;
    std::map<std::uint32_t, ValueLocation> values_;
    std::uint32_t nextValue_ = 1;
    std::map<std::string, std::set<std::uint32_t>> points_;
    static std::uint32_t number(const std::string& value) {
        const auto result = Machine::integer(value);
        if (result > 0xffffffff) throw CommandError("Number is too large");
        return static_cast<std::uint32_t>(result);
    }
    std::string describe(const InspectedVariable& item) {
        if (item.word)
            return describe(item.variable->name,
                            {item.variable->type, *item.word, {}},
                            item.address);
        return "{\"name\":" + jsonString(item.variable->name) +
               ",\"type\":" + jsonString(item.variable->type.name()) +
               ",\"value\":" + jsonString(item.error) + ",\"reference\":0}";
    }
    std::string describe(const std::string& name, const ValueLocation& location,
                         std::optional<std::uint32_t> address) {
        std::uint32_t reference = 0, size = 0;
        std::string text;
        try {
            text = source_.formatValue(location);
            if (!location.type.ranks.empty() && location.word) {
                size = source_.arrayView(location).shape.front();
                if (size && values_.size() < 8192) {
                    reference = nextValue_++;
                    values_.emplace(reference, location);
                }
            }
        } catch (const CommandError& error) {
            text = "<unavailable: " + std::string(error.what()) + ">";
        }
        return "{\"name\":" + jsonString(name) +
               ",\"type\":" + jsonString(location.type.name()) +
               ",\"value\":" + jsonString(text) +
               ",\"reference\":" + std::to_string(reference) +
               ",\"size\":" + std::to_string(size) +
               (address
                    ? ",\"address\":" + jsonString(Machine::address(*address))
                    : "") +
               "}";
    }
    std::string evaluate(const Frame& frame, const std::string& expression) {
        const auto bracket = expression.find('[');
        const auto name = expression.substr(0, bracket);
        auto variables = source_.inspectVariables(frame, false);
        auto arguments = source_.inspectVariables(frame, true);
        for (const auto& argument : arguments) {
            if (frame.instruction && frame.instruction->expression) {
                const auto& visible = frame.function->expressions
                                          .at(*frame.instruction->expression)
                                          .visible;
                if (std::find(visible.begin(), visible.end(),
                              argument.variable->id) != visible.end())
                    variables.push_back(argument);
            }
        }
        const auto found = std::find_if(
            variables.begin(), variables.end(), [&](const auto& variable) {
                return variable.variable->name == name;
            });
        if (found == variables.end())
            throw CommandError("Unknown visible variable: " + name);
        if (bracket == std::string::npos || !found->word)
            return describe(*found);
        ValueLocation location{found->variable->type, *found->word, {}};
        auto address = found->address;
        auto position = bracket;
        while (position < expression.size()) {
            if (expression[position] != '[')
                throw CommandError("Use a variable name followed by [index]");
            const auto end = expression.find(']', position + 1);
            if (end == std::string::npos)
                throw CommandError("Missing ] in array access");
            const auto index =
                number(expression.substr(position + 1, end - position - 1));
            const auto children = source_.children(location, index, 1);
            if (children.empty())
                throw CommandError("Array index is out of range");
            location = children[0].location;
            address = children[0].address;
            position = end + 1;
        }
        return describe(expression, location, address);
    }
    std::string breakpoints(const std::vector<std::string>& words) {
        if (words.size() < 2) throw CommandError("Missing source file");
        std::set<std::uint32_t> desired;
        std::string result = "[";
        for (std::size_t i = 2; i < words.size(); ++i) {
            if (i != 2) result += ',';
            try {
                const auto line = number(words[i]);
                const auto addresses = source_.lineAddresses(words[1], line);
                desired.insert(addresses.begin(), addresses.end());
                result +=
                    "{\"verified\":true,\"line\":" + std::to_string(line) + "}";
            } catch (const std::exception& error) {
                result += "{\"verified\":false,\"message\":" +
                          jsonString(error.what()) + "}";
            }
        }
        points_[words[1]] = std::move(desired);
        std::set<std::uint32_t> all;
        for (const auto& [file, points] : points_)
            all.insert(points.begin(), points.end());
        auto existing = machine_.breakpoints();
        std::sort(existing.begin(), existing.end(),
                  [](const auto& a, const auto& b) { return a.id > b.id; });
        for (const auto& point : existing)
            if (!all.count(point.address)) machine_.removeBreakpoint(point.id);
        existing = machine_.breakpoints();
        for (const auto address : all)
            if (std::none_of(existing.begin(), existing.end(),
                             [&](const auto& point) {
                                 return point.address == address;
                             }))
                machine_.addBreakpoint(address);
        return result + ']';
    }
};
}  // namespace

void ide(Session& session, std::istream& input, std::ostream& output,
         const DebugInfo& info, const std::filesystem::path& root,
         std::size_t stepLimit) {
    Editor editor(session, info, root, stepLimit);
    output << "{\"event\":\"ready\"}\n" << std::flush;
    std::mutex mutex;
    std::condition_variable available;
    std::deque<std::string> commands;
    bool eof = false;
    std::thread worker([&] {
        bool active = true;
        while (active) {
            std::string line;
            {
                std::unique_lock<std::mutex> lock(mutex);
                available.wait(lock, [&] { return eof || !commands.empty(); });
                if (commands.empty()) break;
                line = std::move(commands.front());
                commands.pop_front();
            }
            std::istringstream parser(line);
            std::vector<std::string> words;
            std::string word;
            while (parser >> std::quoted(word)) words.push_back(word);
            try {
                const auto result = editor.execute(words);
                output << "{\"result\":" << result << "}\n" << std::flush;
                active = words.empty() || words[0] != "quit";
            } catch (const std::exception& error) {
                output << "{\"error\":" << jsonString(error.what()) << "}\n"
                       << std::flush;
            }
        }
        try {
            session.close();
        } catch (...) {
        }
    });
    std::string line;
    while (std::getline(input, line)) {
        if (line == "interrupt")
            session.requestInterrupt();
        else {
            std::lock_guard<std::mutex> lock(mutex);
            commands.push_back(std::move(line));
            available.notify_one();
        }
    }
    {
        std::lock_guard<std::mutex> lock(mutex);
        eof = true;
    }
    session.requestInterrupt();
    available.notify_one();
    worker.join();
}
}  // namespace fetor::inspect
