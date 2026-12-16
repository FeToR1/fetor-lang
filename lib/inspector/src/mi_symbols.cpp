#include "mi_symbols.h"

#include <iomanip>
#include <istream>
#include <limits>
#include <map>
#include <ostream>
#include <set>
#include <sstream>

#include "frame_inspector.h"

namespace fetor::inspect {
namespace {
std::string field(const char* name, const std::string& value) {
    return std::string(name) + '=' + mi::quote(value);
}

std::filesystem::path breakpointFile(const DebugInfo& info,
                                     const std::string& file) {
    const auto requested = std::filesystem::u8path(file);
    if (requested.has_parent_path())
        return std::filesystem::absolute(requested);

    // cppdbg can send just the basename for GDB source breakpoints.
    std::set<std::filesystem::path> matches;
    for (const auto& function : info.functions()) {
        const auto candidate = std::filesystem::u8path(function.source.file);
        if (candidate.filename() == requested)
            matches.insert(
                std::filesystem::absolute(candidate).lexically_normal());
    }
    if (matches.size() > 1)
        throw CommandError("Multiple FETOR sources are named " + file);
    return matches.empty() ? std::filesystem::absolute(requested)
                           : *matches.begin();
}

class Symbols {
   public:
    Symbols(const DebugInfo& info, MachineView::Request request)
        : request_(std::move(request)),
          machine_(request_),
          inspect_(machine_, info),
          info_(info) {}

    std::string reply(std::uint64_t stop, const std::string& command,
                      std::istringstream& input, bool sourceFrame) {
        std::vector<std::string> args;
        std::string arg;
        std::optional<std::size_t> level;
        while (input >> std::quoted(arg)) {
            if (arg == "--frame" || arg == "--thread") {
                std::string index;
                if (!(input >> index))
                    throw CommandError("Missing MI frame or thread");
                if (arg == "--frame") level = MachineView::integer(index);
            } else if (arg != "--no-frame-filters")
                args.push_back(std::move(arg));
        }
        if (command == "-symbol-list-lines") {
            if (args.size() != 1 ||
                std::filesystem::u8path(args[0]).extension() != ".fed")
                return {};
            const auto file = breakpointFile(info_, args[0]);
            const auto lines = info_.sourceLines(
                file.u8string(), std::filesystem::current_path());
            std::string result = "done,lines=[";
            for (const auto& [pc, line] : lines) {
                if (result.back() != '[') result += ',';
                result += '{' + field("pc", MachineView::address(pc)) + ',' +
                          field("line", std::to_string(line)) + '}';
            }
            return result + ']';
        }
        if (command == "-fetor-line-addresses" && args.size() == 2) {
            const auto line = MachineView::integer(args[1]);
            if (!line || line > std::numeric_limits<std::uint32_t>::max())
                throw CommandError("Expected a FETOR line number");
            const auto file = breakpointFile(info_, args[0]);
            const auto addresses = info_.lineAddresses(
                file.u8string(), static_cast<std::uint32_t>(line),
                std::filesystem::current_path());
            if (addresses.empty())
                throw CommandError("No executable code at " + args[0] + ':' +
                                   args[1]);
            std::string result = "done," +
                                 field("fullname", file.generic_u8string()) +
                                 ",addresses=[";
            for (auto address : addresses) {
                if (result.back() != '[') result += ',';
                result += mi::quote(MachineView::address(address));
            }
            return result + ']';
        }
        if (command == "-var-assign" && !args.empty() && owns(args.front()))
            throw CommandError(
                "FETOR variables are read-only in the inspector");
        if (!args.empty() && owns(args.back())) {
            const auto& name = args.back();
            if (command == "-var-delete") {
                objects_.erase(name);
                return "done,ndeleted=\"1\"";
            }
            if (command == "-var-show-attributes")
                return "done,status=\"noneditable\"";
            if (command == "-var-evaluate-expression" ||
                command == "-var-update") {
                const auto found = objects_.find(name);
                const bool current =
                    stop && stop == stop_ && found != objects_.end();
                if (command == "-var-update")
                    return current
                               ? "done,changelist=[]"
                               : "done,changelist=[{" + field("name", name) +
                                     ",in_scope=\"false\",type_changed="
                                     "\"false\"}]";
                if (!current)
                    throw CommandError("Variable object is out of scope");
                return "done," + field("value", found->second);
            }
        }
        if (!stop) return {};
        sourceFrame_ = sourceFrame;
        if (stop != stop_) {
            // Read once per stop. Multiple VS Code views inspect the same
            // stack.
            frames_ = inspect_.frames();
            assemblyFrame_.reset();
            objects_.clear();
            selected_ = 0;
            stop_ = stop;
        }
        if (frames_.empty()) return {};
        const auto number = [&](std::size_t index, std::size_t fallback) {
            return index < args.size() ? MachineView::integer(args[index])
                                       : fallback;
        };
        const auto end = frames_.size() - 1;
        if (command == "-stack-list-frames")
            return listFrames(number(0, 0), number(1, end));
        if (command == "-stack-select-frame" && args.size() == 1) {
            const auto frame = MachineView::integer(args[0]);
            if (frame >= frames_.size()) throw CommandError("No such frame");
            selected_ = frame;
            return "done";
        }
        if (command == "-stack-info-frame")
            return "done,frame=" + frameTuple(selected_);
        if (command == "-stack-list-arguments" && !args.empty())
            return listFrames(number(1, 0), number(2, end), &args[0]);
        const auto index = level.value_or(selected_);
        if (index >= frames_.size()) throw CommandError("No such frame");
        const auto& frame = frames_[index];
        if (command == "-stack-list-variables" && !args.empty()) {
            auto result = std::string("done,variables=[");
            bool comma = false;
            for (const auto binding : inspect_.visible(frame)) {
                if (comma) result += ',';
                comma = true;
                result += variable(frame, binding, args[0]);
            }
            return result + ']';
        }
        if (command != "-var-create" || args.size() != 3) return {};
        for (const auto binding : inspect_.visible(frame)) {
            if (binding.variable->name != args.back()) continue;
            const auto name = args.front() == "-"
                                  ? "fetor" + std::to_string(++nextObject_)
                                  : args.front();
            const auto value = inspect_.read(frame, binding);
            objects_[name] = value;
            return "done," + field("name", name) + ",numchild=\"0\"," +
                   field("value", value) + ',' +
                   field("type", binding.variable->type.name());
        }
        return {};
    }

   private:
    MachineView::Request request_;
    MachineView machine_;
    FrameInspector inspect_;
    const DebugInfo& info_;
    std::vector<Frame> frames_;
    std::optional<mi::Record> assemblyFrame_;
    std::uint64_t stop_ = 0;
    std::size_t selected_ = 0, nextObject_ = 0;
    bool sourceFrame_ = false;
    std::map<std::string, std::string> objects_;

    bool owns(const std::string& name) const {
        return name.rfind("fetor", 0) == 0 || objects_.count(name);
    }
    std::string frameTuple(std::size_t level) {
        const auto& frame = frames_.at(level);
        std::string result = '{' + field("level", std::to_string(level)) + ',' +
                             field("addr", MachineView::address(frame.pc)) +
                             ',' + field("func", frame.function->name);
        if (level || sourceFrame_) {
            // cppdbg only requests locals for frames that have a source
            // position.
            const auto& source =
                frame.instruction && frame.instruction->source.line
                    ? frame.instruction->source
                    : frame.function->source;
            if (!source.file.empty() && source.line) {
                const auto path = std::filesystem::u8path(source.file);
                result += ',' + field("file", path.filename().u8string());
                result +=
                    ',' + field("fullname",
                                std::filesystem::absolute(path).u8string());
                result += ',' + field("line", std::to_string(source.line));
            }
        } else {
            // Keep the assembler's source mapping for the current instruction.
            if (!assemblyFrame_)
                assemblyFrame_ = request_("-stack-list-frames 0 0");
            if (const auto* stack = assemblyFrame_->value.find("stack");
                stack && !stack->children.empty())
                for (const auto key : {"file", "fullname", "line"}) {
                    const auto value = stack->children.front().get(key);
                    if (!value.empty()) result += ',' + field(key, value);
                }
        }
        return result + '}';
    }
    std::string variable(const Frame& frame, Binding binding,
                         const std::string& mode) {
        const auto& item = *binding.variable;
        auto result = '{' + field("name", item.name);
        if (binding.argument) result += ",arg=\"1\"";
        if (mode != "0" && mode != "--no-values") {
            result += ',' + field("type", item.type.name());
            result += ',' + field("value", inspect_.read(frame, binding));
        }
        return result + '}';
    }
    std::string listFrames(std::size_t first, std::size_t last,
                           const std::string* arguments = nullptr) {
        std::string result = arguments ? "done,stack-args=[" : "done,stack=[";
        for (auto i = first; i <= last && i < frames_.size(); ++i) {
            if (i != first) result += ',';
            result += "frame=";
            if (!arguments) {
                result += frameTuple(i);
                continue;
            }
            const auto& frame = frames_[i];
            result += '{' + field("level", std::to_string(i)) + ",args=[";
            bool comma = false;
            for (const auto& parameter : frame.function->parameters) {
                if (comma) result += ',';
                comma = true;
                result += variable(frame, {&parameter, true}, *arguments);
            }
            result += "]}";
        }
        return result + ']';
    }
};
}  // namespace

void serveSymbols(const DebugInfo& info, std::istream& input,
                  std::ostream& output) {
    Symbols symbols(info, [&](const std::string& command) {
        output << '?' << command << '\n' << std::flush;
        std::string line;
        if (!std::getline(input, line))
            throw CommandError("MI transport closed");
        const auto reply = mi::parse(line);
        if (!reply || reply->kind != "done")
            throw CommandError(reply ? reply->value.get("msg") : line);
        return *reply;
    });
    for (std::string line; std::getline(input, line);) {
        std::istringstream command(line);
        std::uint64_t stop;
        std::string op;
        if (!(command >> stop >> op)) break;
        const bool sourceFrame = op == "fed";
        if (sourceFrame && !(command >> op)) break;
        const auto name = op.find('-');
        if (name == std::string::npos) break;
        const auto token = op.substr(0, name);
        std::string reply;
        try {
            reply = symbols.reply(stop, op.substr(name), command, sourceFrame);
        } catch (const std::exception& error) {
            reply = "error," + field("msg", error.what());
        }
        output << (reply.empty() ? "." : token + '^' + reply) << '\n'
               << std::flush;
    }
}
}  // namespace fetor::inspect
