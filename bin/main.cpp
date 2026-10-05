#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "fetor/cfg.h"
#include "fetor/dot.h"
#include "fetor/parse.h"

namespace {
namespace fs = std::filesystem;

constexpr const char* usage = "Usage: fetor [-o directory] <input.fed>...\n";

struct Options {
    std::vector<fs::path> inputs;
    fs::path outputDirectory;
};

Options parseArguments(int argc, char* argv[]) {
    Options options;
    bool positional = false;
    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        if (!positional && argument == "--") {
            positional = true;
        } else if (!positional && argument == "-o") {
            if (++i == argc || std::string(argv[i]).empty())
                throw std::runtime_error("-o requires an output directory");
            options.outputDirectory = argv[i];
        } else if (!positional && !argument.empty() && argument[0] == '-') {
            throw std::runtime_error("Unknown option: " + argument);
        } else {
            options.inputs.emplace_back(argument);
        }
    }
    if (options.inputs.empty())
        throw std::runtime_error("At least one input file is required");
    return options;
}

fetor::ParseResult readFile(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input)
        throw std::runtime_error("Cannot open input file: " + path.string());
    std::ostringstream buffer;
    buffer << input.rdbuf();
    if (input.bad())
        throw std::runtime_error("Cannot read input file: " + path.string());
    return fetor::parse(buffer.str());
}

void writeGraph(const fetor::FunctionCFG& graph, const fs::path& path) {
    std::ofstream output(path);
    if (!output)
        throw std::runtime_error("Cannot open output file: " + path.string());
    fetor::writeDot(graph, output);
    output.close();
    if (!output)
        throw std::runtime_error("Cannot write output file: " + path.string());
}

}  // namespace

int main(int argc, char* argv[]) {
    if (argc == 1) {
        std::cerr << usage;
        return 1;
    }
    if (argc == 2 &&
        (std::string(argv[1]) == "--help" || std::string(argv[1]) == "-h")) {
        std::cout << usage;
        return 0;
    }
    try {
        const auto options = parseArguments(argc, argv);
        if (!options.outputDirectory.empty())
            fs::create_directories(options.outputDirectory);

        bool failed = false;
        std::vector<fetor::SourceFile> files;
        for (const auto& path : options.inputs) {
            try {
                auto parsed = readFile(path);
                for (const auto& error : parsed.errors)
                    std::cerr << path.string() << ':' << error.line << ':'
                              << error.column + 1 << ": " << error.message
                              << '\n';
                if (parsed.tree)
                    files.push_back({path.string(), std::move(parsed.tree)});
                else
                    failed = true;
            } catch (const std::exception& error) {
                std::cerr << error.what() << '\n';
                failed = true;
            }
        }

        auto analysis = fetor::analyze(std::move(files));
        for (const auto& error : analysis.errors)
            std::cerr << error.sourceName << ':' << error.location.line << ':'
                      << error.location.column + 1 << ": " << error.message
                      << '\n';
        failed = failed || !analysis.errors.empty();

        std::set<fs::path> outputs;
        for (const auto& graph : analysis.functions) {
            try {
                const fs::path source = graph.sourceName;
                const auto directory = options.outputDirectory.empty()
                                           ? source.parent_path()
                                           : options.outputDirectory;
                const auto path =
                    directory / (source.filename().string() + "." +
                                 graph.function->name + ".dot");
                if (!outputs.insert(fs::absolute(path).lexically_normal())
                         .second)
                    throw std::runtime_error("Output name collision: " +
                                             path.string());
                writeGraph(graph, path);
            } catch (const std::exception& error) {
                std::cerr << error.what() << '\n';
                failed = true;
            }
        }
        return failed ? 1 : 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
