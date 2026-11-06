#include <chrono>
#include <filesystem>
#include <future>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>

#include "console.h"
#include "mi.h"
#include "session.h"

namespace {
using namespace std::chrono_literals;

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

int backend(const std::string& mode) {
    if (mode == "eof") return 0;
    std::string line;
    if (mode == "silent") {
        while (std::getline(std::cin, line)) {
        }
        return 0;
    }
    std::cout << "~\"test backend\\n\"\n(gdb)\n" << std::flush;
    bool active = true;
    while (active && std::getline(std::cin, line)) {
        const auto first = line.find_first_not_of("0123456789");
        if (first == std::string::npos) return 2;
        const auto token = line.substr(0, first), command = line.substr(first);
        const auto done = [&](const std::string& fields = "") {
            std::cout << token << "^done" << fields << "\n(gdb)\n"
                      << std::flush;
        };
        const auto stop = [&](const char* pc) {
            std::cout << "*stopped,reason=\"signal-received\",signal-name="
                         "\"SIGTRAP\","
                         "frame={addr=\""
                      << pc << "\"}\n(gdb)\n"
                      << std::flush;
        };
        if (command == "-gdb-exit") {
            done();
            active = false;
        } else if (command == "-data-list-register-names")
            done(",register-names=[\"PC\",\"FP\"]");
        else if (command == "-data-list-register-values x")
            done(
                ",register-values=[{number=\"0\",value=\"0x16\"},{number=\"1\","
                "value=\"0x8\"}]");
        else if (command == "-data-read-memory-bytes -bank \"Data\" 0x8 8")
            done(
                ",memory=[{begin=\"0x8\",end=\"0x10\",contents="
                "\"0000000000000014\"}]");
        else if (command == "-data-disassemble -s 0x0 -e 0x10 -- 0")
            done(
                ",asm_insns=[{address=\"0x0\",inst=\"init\\t\"},{address="
                "\"0x1\",inst=\"call\\t0x7\"}]");
        else if (command == "-break-insert 0x16")
            done(",bkpt={number=\"0\",addr=\"0x16\",enabled=\"y\"}");
        else if (command == "-break-list")
            done(
                ",BreakpointTable={body=[bkpt={number=\"0\",addr=\"0x16\","
                "enabled=\"y\"}]}");
        else if (command == "-break-delete 0" || command == "-break-enable 0" ||
                 command == "-break-disable 0")
            done();
        else if (command == "-exec-run" ||
                 command == "-exec-next-instruction") {
            if (mode == "stop-first") {
                stop("0x16");
                std::cout << token << "^running\n(gdb)\n" << std::flush;
                continue;
            }
            std::cout << token << "^running\n(gdb)\n" << std::flush;
            if (mode == "drop") return 0;
            if (mode != "timeout") {
                std::this_thread::sleep_for(10ms);
                std::cout << "^running\n*running,thread-id=\"all\"\n*sto"
                          << std::flush;
                std::this_thread::sleep_for(5ms);
                std::cout << "pped,frame={addr=\""
                          << (command == "-exec-run" ? "0x16" : "0x20")
                          << "\"},reason=\"signal-received\"\n(gdb)\n"
                          << std::flush;
            }
        } else if (command == "-exec-interrupt") {
            done();
            stop("0x20");
        } else if (command == "-exec-continue") {
            std::cout << token
                      << "^running\n(gdb)\n@\"Output: 42\\n\"\n"
                         "@\"Finished.\"\n&\"Finished.\"\n"
                         "=thread-group-exited,id=\"i1\",exit-code=\"0\"\n"
                         "*stopped,reason=\"exited-normally\"\n"
                      << std::flush;
            return 0;  // The VM closes the transport after program exit.
        } else {
            std::cout << token << "^error,msg=\"unsupported request\"\n(gdb)\n"
                      << std::flush;
        }
    }
    return 0;
}

void checkParser() {
    using fetor::mi::parse;
    const auto record = parse(
        "17^done,body=[bkpt={number=\"0\",thread-groups=[\"i1\"],frame={args=[]"
        "}}]");
    require(record && record->token == "17" && record->prefix == '^' &&
                record->kind == "done",
            "MI tokens and result classes must survive parsing");
    const auto* body = record->value.find("body");
    require(body && body->children.size() == 1 &&
                body->children[0].name == "bkpt" &&
                body->children[0].get("number") == "0" &&
                body->children[0].find("frame")->find("args")->children.empty(),
            "MI tuples, named list elements and empty arrays must remain "
            "structured");
    const std::string text = std::string("path \\\"\n\t") + '\0' + "\xd0\xb0";
    const auto escaped = parse("@" + fetor::mi::quote(text));
    require(escaped && escaped->value.text == text,
            "MI quoting must preserve bytes and escapes");
    require(parse("~\"\\101\\102\\103\"")->value.text == "ABC",
            "MI octal escapes must decode");
    require(
        parse("(gdb)")->prefix == '>' && !parse("Completed.") && !parse(""),
        "Prompts and transport messages must be distinguished from replies");
    for (const std::string bad : {"^done,x=\"unfinished", "^done,x=[{}",
                                  "^done,x=\"\\9\"", "^done,x=[]garbage"}) {
        bool rejected = false;
        try {
            parse(bad);
        } catch (const std::runtime_error&) {
            rejected = true;
        }
        require(rejected, "Malformed MI must not be silently accepted");
    }
}

void checkConsole(const std::string& executable) {
    std::ostringstream output;
    fetor::inspect::Session session(
        {executable, "--fake", "normal", "space & value", "quote\"", "tail\\"},
        2s, output);
    std::istringstream input(
        "step\ncontinue\nbreak 22\nbreaks\nrun\nregs\nmem Data 8 8\ndisasm 0 "
        "16\nstep\n"
        "disable 0\nenable 0\ndelete 0\nmem Bad 0 1\nbreak -1\nmem Data 0 0\n"
        "disasm 4294967295 2\nunknown\ncontinue\n");
    fetor::inspect::console(session, input, output, false);
    const auto text = output.str();
    for (const auto* expected :
         {"Breakpoint 0 at 0x16", "0  0x16  enabled", "Stopped at 0x16",
          "Stopped at 0x20", "PC = 0x16", "FP = 0x8",
          "0x8: 00 00 00 00 00 00 00 14", "call\t0x7",
          "Error: unsupported request", "Error: Unknown command",
          "Error: Run to a breakpoint first", "42\nProgram finished."})
        require(text.find(expected) != std::string::npos,
                std::string("Missing inspector output: ") + expected);
    require(text.find("^running") == std::string::npos &&
                text.find("Finished.") == std::string::npos &&
                session.finished(),
            "Async execution must finish without exposing MI or duplicate "
            "finish messages");
}

void checkFailures(const std::string& executable) {
    std::ostringstream output;
    {
        fetor::inspect::Session session({executable, "--fake", "timeout"}, 2s,
                                        output);
        auto interrupt = std::async(std::launch::async, [&] {
            std::this_thread::sleep_for(150ms);
            session.requestInterrupt();
        });
        session.request("-exec-run", true);
        interrupt.get();
        require(!session.running() && session.stop(),
                "An editor must be able to pause while execution is pending");
    }
    {
        fetor::inspect::Session session({executable, "--fake", "stop-first"},
                                        1s, output);
        session.request("-exec-run", true);
        require(
            !session.running() && session.stop() && session.started(),
            "A stop before the command result must leave the session stopped");
    }
    for (const std::string mode : {"silent", "eof"}) {
        bool rejected = false;
        try {
            fetor::inspect::Session session({executable, "--fake", mode}, 50ms,
                                            output);
        } catch (const std::runtime_error&) {
            rejected = true;
        }
        require(rejected, "Missing startup replies must fail within a timeout");
    }
    {
        fetor::inspect::Session session({executable, "--fake", "timeout"},
                                        100ms, output);
        std::istringstream input("run\nstep\ninterrupt\nquit\n");
        fetor::inspect::console(session, input, output, false);
        require(
            output.str().find("timed out") != std::string::npos &&
                output.str().find("still running") != std::string::npos &&
                output.str().find("Stopped at 0x20") != std::string::npos,
            "Execution timeouts must allow interruption and a graceful quit");
    }
    {
        fetor::inspect::Session session({executable, "--fake", "drop"}, 1s,
                                        output);
        bool rejected = false;
        try {
            session.request("-exec-run", true);
        } catch (const std::runtime_error&) {
            rejected = true;
        }
        require(rejected, "EOF during execution must not wait forever");
    }
}
}  // namespace

int main(int argc, char** argv) {
    if (argc >= 3 && std::string(argv[1]) == "--fake") {
        if (argc > 3 && (argc != 6 || std::string(argv[3]) != "space & value" ||
                         std::string(argv[4]) != "quote\"" ||
                         std::string(argv[5]) != "tail\\"))
            return 3;
        return backend(argv[2]);
    }
    try {
        checkParser();
        const auto executable = std::filesystem::absolute(argv[0]).u8string();
        checkConsole(executable);
        checkFailures(executable);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
