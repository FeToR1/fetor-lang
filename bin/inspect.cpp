#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

#include "console.h"
#include "debug_info.h"
#include "ide.h"
#include "session.h"

namespace {
const char* usage =
    "Usage: fetor-inspect [--timeout seconds] [--python executable] "
    "[--bridge vm.py] [--input file] [--source-root directory] [--step-limit "
    "count] "
    "[--ide] [program.ptptb]\n"
    "       fetor-inspect [--timeout seconds] [program.ptptb] --backend "
    "command [args...]\n";

struct Options {
    std::chrono::seconds timeout{60};
    std::string python = "python";
    std::filesystem::path bridge = FETOR_BRIDGE_PATH;
    std::filesystem::path binary = "build/vm/current.ptptb";
    std::vector<std::string> backend;
    std::filesystem::path sourceRoot = std::filesystem::current_path();
    std::size_t stepLimit = 10000;
    bool binarySpecified = false;
    bool ide = false;
    std::optional<std::filesystem::path> input;
};

Options parse(int argc, char** argv) {
    Options result;
    bool binary = false;
    for (int i = 1; i < argc; ++i) {
        const std::string option = argv[i];
        if (option == "--ide") {
            result.ide = true;
            continue;
        }
        if (option == "--backend") {
            while (++i < argc) result.backend.emplace_back(argv[i]);
            if (result.backend.empty())
                throw std::invalid_argument(
                    "--backend requires a command and replaces program.ptptb");
            return result;
        }
        if (option == "--timeout" || option == "--python" ||
            option == "--bridge" || option == "--source-root" ||
            option == "--step-limit" || option == "--input") {
            if (++i == argc)
                throw std::invalid_argument("Missing value for " + option);
            const std::string value = argv[i];
            if (option == "--python")
                result.python = value;
            else if (option == "--bridge")
                result.bridge = std::filesystem::u8path(value);
            else if (option == "--source-root")
                result.sourceRoot = std::filesystem::u8path(value);
            else if (option == "--input")
                result.input = std::filesystem::u8path(value);
            else if (option == "--step-limit") {
                std::size_t end = 0;
                const auto limit = std::stoull(value, &end);
                if (end != value.size() || limit < 1 || limit > 1000000)
                    throw std::invalid_argument(
                        "--step-limit must be between 1 and 1000000");
                result.stepLimit = static_cast<std::size_t>(limit);
            } else {
                std::size_t end = 0;
                long long seconds = 0;
                try {
                    seconds = std::stoll(value, &end);
                } catch (const std::exception&) {
                    throw std::invalid_argument(
                        "--timeout must be between 1 and 600 seconds");
                }
                if (end != value.size() || seconds < 1 || seconds > 600)
                    throw std::invalid_argument(
                        "--timeout must be between 1 and 600 seconds");
                result.timeout = std::chrono::seconds(seconds);
            }
        } else if (!option.empty() && option[0] == '-') {
            throw std::invalid_argument("Unknown option: " + option);
        } else {
            if (binary) throw std::invalid_argument("Expected one binary file");
            result.binary = std::filesystem::u8path(option);
            binary = true;
            result.binarySpecified = true;
        }
    }
    return result;
}
}  // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string(argv[1]) == "--help") {
        std::cout << usage;
        return 0;
    }
    try {
        auto options = parse(argc, argv);
        std::optional<fetor::inspect::DebugInfo> debug;
        if (options.input && !options.backend.empty())
            throw std::invalid_argument(
                "--input requires the RemoteTasks backend");
        if (!options.backend.empty() && options.binarySpecified)
            debug = fetor::inspect::DebugInfo::load(options.binary);
        if (options.backend.empty()) {
            if (options.binary.extension() != ".ptptb")
                throw std::runtime_error(
                    "Assemble the .asm file first; the inspector opens .ptptb "
                    "binaries");
            if (!std::filesystem::is_regular_file(options.binary))
                throw std::runtime_error("Binary file not found: " +
                                         options.binary.u8string());
            if (!std::filesystem::is_regular_file(options.bridge))
                throw std::runtime_error("RemoteTasks bridge not found: " +
                                         options.bridge.u8string());
            debug = fetor::inspect::DebugInfo::load(options.binary);
            options.backend = {
                options.python, "-B",
                std::filesystem::absolute(options.bridge).u8string(), "debug",
                std::filesystem::absolute(options.binary).u8string()};
            if (options.input) {
                if (!std::filesystem::is_regular_file(*options.input))
                    throw std::runtime_error("Input file not found");
                options.backend.push_back("--input");
                options.backend.push_back(
                    std::filesystem::absolute(*options.input).u8string());
            }
        }
#ifdef _WIN32
        const bool prompt = _isatty(_fileno(stdin)) != 0;
#else
        const bool prompt = isatty(STDIN_FILENO) != 0;
#endif
        if (options.ide) {
            if (!debug || debug->version < 3)
                throw std::runtime_error(
                    "Rebuild the binary with debug information version 3");
            fetor::inspect::IdeOutput events(std::cout);
            fetor::inspect::Session session(options.backend, options.timeout,
                                            events);
            events.flush();
            fetor::inspect::ide(session, std::cin, std::cout, *debug,
                                options.sourceRoot, options.stepLimit);
        } else {
            fetor::inspect::Session session(options.backend, options.timeout,
                                            std::cout);
            fetor::inspect::console(session, std::cin, std::cout, prompt,
                                    debug ? &*debug : nullptr,
                                    options.sourceRoot, options.stepLimit);
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Inspector: " << error.what() << '\n';
        return 1;
    }
}
