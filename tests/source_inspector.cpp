#include <algorithm>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>

#include "console.h"
#include "debug_info.h"
#include "ide.h"
#include "machine.h"
#include "session.h"
#include "source_debugger.h"

namespace {
using namespace fetor::inspect;
void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

int backend(bool hold = false, bool input = false) {
    std::uint32_t pc = 0, fp = 0;
    std::uint64_t x = 0;
    unsigned readBytes = 0;
    std::vector<std::pair<std::uint32_t, bool>> points;
    bool finished = false;
    const auto step = [&]() {
        switch (pc) {
            case 0:
                pc = 1;
                break;
            case 1:
                pc = 7;
                fp = 8;
                break;
            case 7:
                pc = 12;
                break;
            case 12:
                if (input && readBytes < 2) {
                    ++readBytes;
                    break;
                }
                readBytes = 0;
                pc = 22;
                x = 20;
                break;
            case 22:
                pc = 32;
                break;
            case 32:
                pc = 47;
                break;
            case 47:
                pc = 57;
                break;
            case 57:
                pc = 67;
                x = 42;
                break;
            case 67:
                pc = 77;
                break;
            case 77:
                pc = 83;
                std::cout << "@\"Output: 42\"\n";
                break;
            case 83:
                pc = 89;
                std::cout << "@\"Output: \\n\"\n";
                break;
            case 89:
                pc = 95;
                break;
            case 95:
                pc = 6;
                fp = 0;
                break;
            case 6:
                finished = true;
                break;
            default:
                throw std::runtime_error("Invalid fake PC");
        }
    };
    std::cout << "(gdb)\n" << std::flush;
    std::string line;
    while (std::getline(std::cin, line)) {
        const auto first = line.find_first_not_of("0123456789");
        const auto token = line.substr(0, first), command = line.substr(first);
        const auto done = [&](const std::string& value = "") {
            std::cout << token << "^done" << value << "\n(gdb)\n" << std::flush;
        };
        if (command == "-gdb-exit") {
            done();
            return 0;
        }
        if (command == "-data-list-register-names")
            done(",register-names=[\"PC\",\"FP\",\"ILEN\"]");
        else if (command == "-data-list-register-values x")
            done(",register-values=[{number=\"0\",value=\"" +
                 Machine::address(pc) + "\"},{number=\"1\",value=\"" +
                 Machine::address(fp) + "\"},{number=\"2\",value=\"" +
                 std::to_string(readBytes) + "\"}]");
        else if (command.rfind("-break-insert ", 0) == 0) {
            const auto address = static_cast<std::uint32_t>(
                Machine::integer(command.substr(14)));
            points.push_back({address, true});
            std::sort(points.begin(), points.end());
            // Table indices can change after each insertion/deletion.
            done(",bkpt={number=\"0\",addr=\"" + Machine::address(address) +
                 "\"}");
        } else if (command == "-break-list") {
            std::string rows;
            for (std::size_t i = 0; i < points.size(); ++i) {
                if (i) rows += ',';
                rows += "{number=\"" + std::to_string(i) + "\",addr=\"" +
                        Machine::address(points[i].first) + "\",enabled=\"" +
                        (points[i].second ? "y" : "n") + "\"}";
            }
            done(",BreakpointTable={body=[" + rows + "]}");
        } else if (command.rfind("-break-delete ", 0) == 0) {
            const auto id = Machine::integer(command.substr(14));
            if (id >= points.size())
                throw std::runtime_error(
                    "Invalid fake breakpoint ID: " + command +
                    ", size=" + std::to_string(points.size()));
            points.erase(points.begin() + id);
            done();
        } else if (command.rfind("-break-enable ", 0) == 0 ||
                   command.rfind("-break-disable ", 0) == 0) {
            const bool enabled = command.rfind("-break-enable ", 0) == 0;
            const auto id = Machine::integer(command.substr(enabled ? 14 : 15));
            require(id < points.size(),
                    "Invalid fake breakpoint ID: " + command +
                        ", size=" + std::to_string(points.size()));
            points[id].second = enabled;
            done();
        } else if (command.rfind("-data-read-memory-bytes ", 0) == 0) {
            std::istringstream args(command);
            std::string name, bank, address, count;
            args >> name >> name >> std::quoted(bank) >> address >> count;
            const auto begin = Machine::integer(address),
                       size = Machine::integer(count);
            require((bank == "Data" || bank == "Constants") &&
                        begin + size <= 65536,
                    "Unexpected fake memory request");
            std::vector<unsigned char> data(65536);
            data[7] = 6;
            for (unsigned i = 0; i < 8; ++i)
                data[8 + i] = static_cast<unsigned char>(x >> ((7 - i) * 8));
            const auto put = [&](std::size_t address, std::uint64_t word,
                                 unsigned bytes = 8) {
                for (unsigned i = 0; i < bytes; ++i)
                    data[address + i] = static_cast<unsigned char>(
                        word >> ((bytes - 1 - i) * 8));
            };
            put(16, 1);
            put(24, 0xffffffffffffffffULL);
            put(32, 0xfffffffffffffffbULL);
            put(40, (std::uint64_t{0x80000400} << 32) | 3);
            put(48, 0x416);
            put(56, 255);
            put(64, 0xffffffff80000000ULL);
            put(72, 0xffffffff);
            put(80, 2048);
            put(88, 2304);
            put(96, (std::uint64_t{16} << 32) | 2);
            put(104, 65000);
            put(112, 0xdeadbeef);
            put(120, 99);
            data[1024] = 0xd0;
            data[1025] = 0xb0;
            data[1026] = 10;
            put(2048, 2, 4);
            put(2052, 4, 4);
            put(2056, 2, 4);
            put(2060, 2, 4);
            for (unsigned i = 0; i < 4; ++i) put(2064 + i * 8, i + 1);
            put(2304, 1, 4);
            put(2308, 2, 4);
            put(2312, 2, 4);
            put(2316, 2400);
            put(2400, 1, 4);
            put(2404, 2, 4);
            put(2408, 2, 4);
            put(2412, 7);
            put(2420, 8);
            if (bank == "Constants") {
                data.assign(65536, 0);
                data[16] = 'o';
                data[17] = 'k';
            }
            std::ostringstream bytes;
            for (auto i = begin; i < begin + size; ++i)
                bytes << std::hex << std::setfill('0') << std::setw(2)
                      << unsigned(data[i]);
            done(",memory=[{begin=\"" + address + "\",end=\"" +
                 Machine::address(static_cast<std::uint32_t>(begin + size)) +
                 "\",contents=\"" + bytes.str() + "\"}]");
        } else if (command == "-exec-interrupt") {
            pc = 12;
            fp = 8;
            done();
            std::cout << "*stopped,reason=\"signal-received\",signal-name="
                         "\"SIGTRAP\",frame={addr=\"0xc\"}\n(gdb)\n"
                      << std::flush;
        } else if (command == "-exec-run" || command == "-exec-continue" ||
                   command == "-exec-next-instruction") {
            if (command == "-exec-run") {
                pc = 0;
                fp = 0;
                x = 0;
            }
            std::cout << token << "^running\n(gdb)\n" << std::flush;
            if (hold && command == "-exec-run") continue;
            if (command == "-exec-next-instruction")
                step();
            else {
                // Continue skips the breakpoint where execution was already
                // stopped.
                if (command != "-exec-run") step();
                for (unsigned tick = 0; tick < 100 && !finished; ++tick) {
                    const auto point = std::find_if(
                        points.begin(), points.end(), [&](auto value) {
                            return value.second && value.first == pc;
                        });
                    if (point != points.end()) break;
                    step();
                }
            }
            if (finished) {
                std::cout << "*stopped,reason=\"exited-normally\"\n"
                          << std::flush;
                return 0;
            }
            std::cout << "*stopped,reason=\"signal-received\",signal-name="
                         "\"SIGTRAP\",frame={addr=\""
                      << Machine::address(pc) << "\"}\n(gdb)\n"
                      << std::flush;
        } else
            throw std::runtime_error("Unexpected fake command: " + command);
    }
    return 0;
}

DebugInfo symbols() {
    DebugInfo result;
    result.version = 3;
    DebugFunction main;
    main.name = "main";
    main.entry = 7;
    main.end = 96;
    main.frameBytes = 40;
    main.source = {"examples/debug/main.fed", 1, 0};
    main.result = {"int", {}};
    main.locals.push_back({0, "x", {"int", {}}, 0, {main.source.file, 2, 4}});
    for (const auto [line, pc] :
         {std::pair{3u, 12u}, {4u, 22u}, {5u, 67u}, {6u, 89u}})
        main.expressions.push_back({{main.source.file, line, 4}, pc, {0}});
    result.functions.push_back(main);
    const std::uint32_t pcs[] = {0,  1,  6,  7,  12, 22, 32, 47,
                                 57, 67, 77, 83, 89, 95, 96};
    for (std::size_t i = 0; i + 1 < std::size(pcs); ++i) {
        DebugInstruction instruction{
            pcs[i], pcs[i + 1], {}, {main.source.file, 1, 0}, {}};
        if (pcs[i] >= 12) {
            const auto group = pcs[i] < 22   ? 0u
                               : pcs[i] < 67 ? 1u
                               : pcs[i] < 89 ? 2u
                                             : 3u;
            instruction.expression = group;
            instruction.source = main.expressions[group].source;
            if (pcs[i] >= 22) instruction.initialized = {0};
        }
        result.instructions.push_back(std::move(instruction));
    }
    return result;
}

void checkValues(const std::string& executable) {
    auto debug = symbols();
    const std::vector<std::pair<std::string, DebugType>> values = {
        {"truth", {"bool", {}}},     {"huge", {"ulong", {}}},
        {"negative", {"long", {}}},  {"text", {"string", {}}},
        {"letter", {"char", {}}},    {"narrow", {"byte", {}}},
        {"minint", {"int", {}}},     {"maxuint", {"uint", {}}},
        {"matrix", {"int", {2}}},    {"nested", {"int", {1, 1}}},
        {"literal", {"string", {}}}, {"bad", {"int", {1}}},
        {"pending", {"int", {}}}};
    auto& main = debug.functions[0];
    main.frameBytes = 112;
    for (std::size_t i = 0; i < values.size(); ++i) {
        const auto id = static_cast<std::uint32_t>(i + 1);
        main.locals.push_back({id, values[i].first, values[i].second,
                               static_cast<std::int32_t>((i + 1) * 8),
                               main.source});
        for (auto& expression : main.expressions)
            expression.visible.push_back(id);
        if (values[i].first != "pending")
            for (auto& instruction : debug.instructions)
                instruction.initialized.push_back(id);
    }
    std::ostringstream output;
    Session session({executable, "--fake"}, std::chrono::seconds(3), output);
    std::istringstream commands(
        "start\nprint x\nnext\nlocals\nargs\nprint missing\nquit\n");
    console(session, commands, output, false, &debug, FETOR_TEST_ROOT);
    const auto text = output.str();
    for (const auto* expected :
         {"x = <may be uninitialized>", "x: int = 20", "truth: bool = true",
          "huge: ulong = 18446744073709551615", "negative: long = -5",
          "text: string = \"\xd0\xb0\\n\"", "letter: char = '\xd0\x96'",
          "narrow: byte = 255", "minint: int = -2147483648",
          "maxuint: uint = 4294967295", "matrix: int(,) = [[1, 2], [3, 4]]",
          "nested: int()() = [[7, 8], null]", "literal: string = \"ok\"",
          "bad: int() = <unavailable:", "pending: int = <may be uninitialized>",
          "No parameters.", "Variable is not visible: missing"})
        require(text.find(expected) != std::string::npos,
                std::string("Missing value: ") + expected + "\n" + text);
}

void checkShadow(const std::string& executable) {
    auto debug = symbols();
    debug.functions[0].locals.push_back(
        {99, "x", {"int", {}}, 112, {"examples/debug/main.fed", 4, 0}});
    debug.functions[0].expressions[1].visible = {99};
    for (auto& instruction : debug.instructions)
        if (instruction.expression == 1) instruction.initialized.push_back(99);
    std::ostringstream output;
    Session session({executable, "--fake"}, std::chrono::seconds(3), output);
    std::istringstream commands("start\nnext\nprint x\nnext\nprint x\nquit\n");
    console(session, commands, output, false, &debug, FETOR_TEST_ROOT);
    require(output.str().find("x = 99") != std::string::npos &&
                output.str().find("x = 42") != std::string::npos,
            "Shadowed variables must resolve through lexical binding IDs");
}

void checkTemporaryPoints(const std::string& executable) {
    auto debug = symbols();
    DebugFunction caller;
    caller.name = "caller";
    caller.source = debug.functions[0].source;
    caller.entry = 0;
    caller.end = 7;
    debug.functions.push_back(caller);
    std::ostringstream output;
    Session session({executable, "--fake"}, std::chrono::seconds(3), output);
    std::istringstream commands(
        "breakline 5\ndisable 0\nstart\nnext\nnext\nbreaks\n"
        "breakline 5\nbreaks\nquit\n");
    console(session, commands, output, false, &debug, FETOR_TEST_ROOT);
    const auto text = output.str();
    require(
        text.find("0  0x43  disabled") != std::string::npos &&
            text.find("0  0x43  enabled") != std::string::npos &&
            text.find("1  0x") == std::string::npos &&
            text.find("Error:") == std::string::npos,
        "Temporary points must preserve user points and their state:\n" + text);
}

void checkValueViews(const std::string& executable) {
    const auto debug = symbols();
    std::ostringstream output;
    Session session({executable, "--fake"}, std::chrono::seconds(3), output);
    Machine machine(session);
    SourceDebugger source(machine, debug, FETOR_TEST_ROOT);
    source.start();
    require(!source.inspectVariables(source.current(), false)[0].word,
            "Uninitialized value must not expose frame memory");
    source.stepIn();
    require(source.current().pc == 22,
            "Step in must reach the next expression");
    auto frame = source.current();
    frame.fp = 120;
    require(source.inspectVariables(frame, false)[0].word == 99,
            "Variables must use the selected frame rather than current FP");
    const ValueLocation matrix{{"int", {2}}, 2048, {}};
    const auto rows = source.children(matrix, 0, 10);
    require(rows.size() == 2 && rows[1].name == "[1]" &&
                source.formatValue(rows[1].location) == "[3, 4]",
            "Matrix rows must preserve their shape and memory offset");
    const auto cells = source.children(rows[1].location, 1, 1);
    require(cells.size() == 1 && cells[0].name == "[1]" &&
                source.formatValue(cells[0].location) == "4" &&
                cells[0].address == 2088,
            "Array paging must preserve indices and element addresses");
    const auto nested = source.children({{"int", {1, 1}}, 2304, {}}, 0, 2);
    require(source.formatValue(nested[0].location) == "[7, 8]" &&
                source.formatValue(nested[1].location) == "null",
            "Nested array children must preserve reference types");
    source.stepOut();
    require(machine.finished(), "Step out of main must finish the program");
}

void checkRestartableInput(const std::string& executable) {
    const auto debug = symbols();
    std::ostringstream output;
    Session session({executable, "--fake-input"}, std::chrono::seconds(3),
                    output);
    Machine machine(session);
    SourceDebugger source(machine, debug, FETOR_TEST_ROOT);
    source.start();
    source.next();
    require(source.current().pc == 22 &&
                source.inspectVariables(source.current(), false)[0].word == 20,
            "A source step must finish a restarted input instruction");
}
}  // namespace

int main(int argc, char** argv) {
    if (argc == 2 && (std::string(argv[1]) == "--fake" ||
                      std::string(argv[1]) == "--fake-hold" ||
                      std::string(argv[1]) == "--fake-input"))
        return backend(std::string(argv[1]) == "--fake-hold",
                       std::string(argv[1]) == "--fake-input");
    try {
        const auto executable = std::filesystem::absolute(argv[0]).u8string();
        if (argc == 2 && (std::string(argv[1]) == "--ide-fake" ||
                          std::string(argv[1]) == "--ide-fake-hold")) {
            IdeOutput events(std::cout);
            Session session({executable, std::string(argv[1]) == "--ide-fake"
                                             ? "--fake"
                                             : "--fake-hold"},
                            std::chrono::seconds(3), events);
            events.flush();
            auto debug = symbols();
            auto& main = debug.functions[0];
            main.frameBytes = 112;
            main.locals.push_back({1, "matrix", {"int", {2}}, 72, main.source});
            main.locals.push_back(
                {2, "nested", {"int", {1, 1}}, 80, main.source});
            main.locals.push_back({3, "huge", {"ulong", {}}, 16, main.source});
            for (auto& expression : main.expressions)
                expression.visible.insert(expression.visible.end(), {1, 2, 3});
            for (auto& instruction : debug.instructions)
                instruction.initialized.insert(instruction.initialized.end(),
                                               {1, 2, 3});
            ide(session, std::cin, std::cout, debug, FETOR_TEST_ROOT);
            return 0;
        }
        checkValues(executable);
        checkShadow(executable);
        checkTemporaryPoints(executable);
        checkValueViews(executable);
        checkRestartableInput(executable);
        const auto debug = symbols();
        std::ostringstream output;
        Session session(
            {std::filesystem::absolute(argv[0]).u8string(), "--fake"},
            std::chrono::seconds(3), output);
        std::istringstream commands(
            "\xef\xbb\xbf"
            "start\nwhere 0\nbt\nnext\nbreakline 5\nnext\nbreaks\ndeleteline "
            "5\nbreaks\nnext\nnext\n");
        console(session, commands, output, false, &debug, FETOR_TEST_ROOT);
        const auto text = output.str();
        for (const auto* expected :
             {"main.fed:3 in main", "main.fed:4 in main", "main.fed:5 in main",
              "main.fed:6 in main", "#0 main()", "Breakpoint 0 at",
              "0  0x43  enabled", "Removed 1 breakpoint", "No breakpoints.",
              "42\n", "Program finished."})
            require(text.find(expected) != std::string::npos,
                    std::string("Missing source output: ") + expected + "\n" +
                        text);
        require(text.find("Error:") == std::string::npos,
                "Source command failed: " + text);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
