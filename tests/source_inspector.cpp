#include <algorithm>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>

#include "check.h"
#include "console.h"
#include "debug_info.h"
#include "machine.h"
#include "mi_symbols.h"
#include "session.h"

namespace {
using namespace fetor::inspect;
using fetor::test::require;

int backend() {
    std::uint32_t pc = 0, fp = 0;
    std::uint64_t x = 0;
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
            done(",register-names=[\"PC\",\"FP\"]");
        else if (command == "-data-list-register-values x")
            done(",register-values=[{number=\"0\",value=\"" +
                 Machine::address(pc) + "\"},{number=\"1\",value=\"" +
                 Machine::address(fp) + "\"}]");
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
            put(128, 4096);
            put(4096, 300, 4);
            put(4100, 3, 4);
            put(4104, 42);
            put(4112, 5000);
            put(4120, 4096);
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
        } else if (command == "-exec-run" || command == "-exec-continue" ||
                   command == "-exec-next-instruction") {
            if (command == "-exec-run") {
                pc = 0;
                fp = 0;
                x = 0;
            }
            std::cout << token << "^running\n(gdb)\n" << std::flush;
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

DebugInfo::Records symbols() {
    DebugInfo::Records result;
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
    auto records = symbols();
    records.classes.emplace(300, DebugClass{{"Truck<int>", {}},
                                            {{"id", {"int", {}}},
                                             {"capacity", {"int", {}}},
                                             {"next", {"Vehicle<int>", {}}}}});
    const std::vector<std::pair<std::string, DebugType>> values = {
        {"truth", {"bool", {}}},     {"huge", {"ulong", {}}},
        {"negative", {"long", {}}},  {"text", {"string", {}}},
        {"letter", {"char", {}}},    {"narrow", {"byte", {}}},
        {"minint", {"int", {}}},     {"maxuint", {"uint", {}}},
        {"matrix", {"int", {2}}},    {"nested", {"int", {1, 1}}},
        {"literal", {"string", {}}}, {"bad", {"int", {1}}},
        {"pending", {"int", {}}},    {"vehicle", {"Vehicle<int>", {}}}};
    auto& main = records.functions[0];
    main.frameBytes = 128;
    for (std::size_t i = 0; i < values.size(); ++i) {
        const auto id = static_cast<std::uint32_t>(i + 1);
        main.locals.push_back(
            {id, values[i].first, values[i].second,
             static_cast<std::int32_t>(
                 values[i].first == "vehicle" ? 120 : (i + 1) * 8),
             main.source});
        for (auto& expression : main.expressions)
            expression.visible.push_back(id);
        if (values[i].first != "pending")
            for (auto& instruction : records.instructions)
                instruction.initialized.push_back(id);
    }
    const DebugInfo debug(std::move(records));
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
          "vehicle: Vehicle<int> = Truck<int> {id = 42, capacity = 5000, next "
          "= <cycle>}",
          "No parameters.", "Variable is not visible: missing"})
        require(text.find(expected) != std::string::npos,
                std::string("Missing value: ") + expected + "\n" + text);
}

void checkShadow(const std::string& executable) {
    auto records = symbols();
    records.functions[0].locals.push_back(
        {99, "x", {"int", {}}, 112, {"examples/debug/main.fed", 4, 0}});
    records.functions[0].expressions[1].visible = {99};
    for (auto& instruction : records.instructions)
        if (instruction.expression == 1) instruction.initialized.push_back(99);
    const DebugInfo debug(std::move(records));
    std::ostringstream output;
    Session session({executable, "--fake"}, std::chrono::seconds(3), output);
    std::istringstream commands("start\nnext\nprint x\nnext\nprint x\nquit\n");
    console(session, commands, output, false, &debug, FETOR_TEST_ROOT);
    require(output.str().find("x = 99") != std::string::npos &&
                output.str().find("x = 42") != std::string::npos,
            "Shadowed variables must resolve through lexical binding IDs");
}

void checkMiSymbols() {
    auto records = symbols();
    DebugFunction callee{};
    callee.name = "callee";
    callee.entry = 0x70;
    callee.end = 0x71;
    callee.source = {"examples/debug/flow.fed", 2, 0};
    records.functions.push_back(callee);
    const DebugInfo debug(std::move(records));
    std::istringstream input(
        "0 1-fetor-line-addresses \"main.fed\" 5\n"
        "0 2-fetor-line-addresses \"examples/debug/main.fed\" 99\n"
        "0 3-symbol-list-lines \"main.fed\"\n"
        "1 5-stack-list-frames 0 1000\n"
        "^done,register-names=[\"PC\",\"FP\"]\n"
        "^done,register-values=[{number=\"0\",value=\"0x16\"},"
        "{number=\"1\",value=\"0x8\"}]\n"
        "^done,memory=[{begin=\"0x0\",contents=\"0000000000000006\"}]\n"
        "^done,stack=[frame={file=\"debug.asm\",line=\"12\"}]\n"
        "1 6-stack-list-variables 0\n"
        "1 7-var-create - * \"x\"\n"
        "^done,memory=[{begin=\"0x8\",contents=\"0000000000000014\"}]\n"
        "2 8-stack-list-frames 0 1000\n"
        "^done,register-values=[{number=\"0\",value=\"0x70\"},"
        "{number=\"1\",value=\"0x30\"}]\n"
        "^done,memory=[{begin=\"0x28\",contents=\"0000000800000043\"}]\n"
        "^done,memory=[{begin=\"0x0\",contents=\"0000000000000006\"}]\n"
        "^done,stack=[frame={file=\"debug.asm\",line=\"20\"}]\n"
        "2 9-stack-select-frame 1\n"
        "2 10-var-create - * \"x\"\n"
        "^done,memory=[{begin=\"0x8\",contents=\"000000000000002a\"}]\n"
        "2 fed 11-stack-select-frame 0\n"
        "2 fed 12-stack-info-frame\n");
    std::ostringstream output;
    serveSymbols(debug, input, output);
    const auto replies = output.str();
    for (const auto* expected :
         {"1^done,fullname=\"",
          "examples/debug/main.fed\",addresses=[\"0x43\"]",
          "2^error,msg=\"No executable code at examples/debug/main.fed:99\"",
          "3^done,lines=[", "{pc=\"0x43\",line=\"5\"}",
          "5^done,stack=[frame={level=\"0\",addr=\"0x16\",func=\"main\","
          "file=\"debug.asm\",line=\"12\"}]",
          "6^done,variables=[{name=\"x\"}]",
          "7^done,name=\"fetor1\",numchild=\"0\",value=\"20\",type=\"int\"",
          "frame={level=\"1\",addr=\"0x43\",func=\"main\",file=\"main.fed\","
          "fullname=",
          "10^done,name=\"fetor2\",numchild=\"0\",value=\"42\",type=\"int\"",
          "12^done,frame={level=\"0\",addr=\"0x70\",func=\"callee\",file="
          "\"flow.fed\""})
        require(
            replies.find(expected) != std::string::npos,
            std::string("Missing MI response: ") + expected + "\n" + replies);
}

void checkTemporaryPoints(const std::string& executable) {
    auto records = symbols();
    DebugFunction caller;
    caller.name = "caller";
    caller.source = records.functions[0].source;
    caller.entry = 0;
    caller.end = 7;
    records.functions.insert(records.functions.begin(), std::move(caller));
    const DebugInfo debug(std::move(records));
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
}  // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string(argv[1]) == "--fake") return backend();
    try {
        const auto executable = std::filesystem::absolute(argv[0]).u8string();
        checkValues(executable);
        checkShadow(executable);
        checkMiSymbols();
        checkTemporaryPoints(executable);
        const DebugInfo debug(symbols());
        std::ostringstream output;
        Session session({executable, "--fake"}, std::chrono::seconds(3),
                        output);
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
        std::ostringstream invalidOutput;
        Session invalidSession({executable, "--fake"}, std::chrono::seconds(3),
                               invalidOutput);
        std::istringstream invalidCommands(
            "where 18446744073709551616\n"
            "breakline 18446744073709551616\n"
            "help\nquit\n");
        console(invalidSession, invalidCommands, invalidOutput, false, &debug);
        require(invalidOutput.str().find(
                    "Error: Number exceeds 32 bits\n"
                    "Error: Number exceeds 32 bits\nrun ") != std::string::npos,
                "Overflow in source commands must leave the session usable");
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
