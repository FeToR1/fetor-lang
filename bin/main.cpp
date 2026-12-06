#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "fetor/cfg.h"
#include "fetor/codegen.h"
#include "fetor/dot.h"
#include "fetor/ir.h"
#include "fetor/parse.h"

namespace {
namespace fs = std::filesystem;

constexpr const char* usage =
    "Usage: fetor [--ast | --asm file] [--cfg] [--no-opt] [-o directory] "
    "<input.fed>...\n"
    "With --ast, the default output directory is build/ast.\n";

struct Options {
    std::vector<fs::path> inputs;
    fs::path outputDirectory;
    fs::path assemblyFile;
    bool ast = false;
    bool cfg = false;
    bool optimize = true;
};

Options parseArguments(int argc, char* argv[]) {
    Options options;
    bool positional = false;
    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        if (!positional && argument == "--") {
            positional = true;
        } else if (!positional && argument == "--ast") {
            options.ast = true;
        } else if (!positional && argument == "--asm") {
            if (++i == argc || std::string(argv[i]).empty())
                throw std::runtime_error("--asm requires an output file");
            options.assemblyFile = argv[i];
        } else if (!positional && argument == "--cfg") {
            options.cfg = true;
        } else if (!positional && argument == "--no-opt") {
            options.optimize = false;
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
    if (options.ast && (!options.assemblyFile.empty() || options.cfg))
        throw std::runtime_error(
            "--ast cannot be combined with --asm or --cfg");
    if (!options.assemblyFile.empty() && !options.cfg &&
        !options.outputDirectory.empty())
        throw std::runtime_error("-o requires --cfg when using --asm");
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

struct ParsedFiles {
    std::vector<fetor::SourceFile> files;
    bool success = true;
};

ParsedFiles readFiles(const std::vector<fs::path>& paths) {
    ParsedFiles result;
    for (const auto& path : paths) {
        try {
            auto parsed = readFile(path);
            for (const auto& error : parsed.errors)
                std::cerr << path.string() << ':' << error.line << ':'
                          << error.column + 1 << ": " << error.message << '\n';
            if (parsed.tree)
                result.files.push_back({path.string(), std::move(parsed.tree)});
            else
                result.success = false;
        } catch (const std::exception& error) {
            std::cerr << error.what() << '\n';
            result.success = false;
        }
    }
    return result;
}

std::set<fs::path> resolveLibraries(const fetor::vm::Program& program) {
    std::set<fs::path> libraries;
    for (const auto& library : program.libraries) {
        const auto path = fs::path(library.origin.sourceName).parent_path() /
                          fs::u8path(library.path);
        if (!fs::is_regular_file(path))
            throw std::runtime_error(
                library.origin.sourceName + ':' +
                std::to_string(library.origin.location.line) +
                ": Cannot find ASM library " + path.string());
        libraries.insert(fs::canonical(path));
    }
    return libraries;
}

void printErrors(const std::vector<fetor::AnalysisError>& errors) {
    for (const auto& error : errors)
        std::cerr << error.sourceName << ':' << error.location.line << ':'
                  << error.location.column + 1 << ": " << error.message << '\n';
}

template <typename Write>
void writeOutput(const fs::path& path, std::set<fs::path>& outputs,
                 Write write) {
    if (fs::exists(path)) {
        for (const auto& existing : outputs)
            if (fs::exists(existing) && fs::equivalent(path, existing))
                throw std::runtime_error("Output name collision: " +
                                         path.string());
    }
    if (!outputs.insert(fs::absolute(path).lexically_normal()).second)
        throw std::runtime_error("Output name collision: " + path.string());
    if (!path.parent_path().empty()) fs::create_directories(path.parent_path());
    std::ofstream output(path);
    if (!output)
        throw std::runtime_error("Cannot open output file: " + path.string());
    write(output);
    output.close();
    if (!output)
        throw std::runtime_error("Cannot write output file: " + path.string());
}

template <typename Graph>
void writeGraph(const Graph& graph, const fs::path& path,
                std::set<fs::path>& outputs) {
    writeOutput(path, outputs,
                [&](std::ostream& output) { fetor::writeDot(graph, output); });
}

fs::path outputPath(const fs::path& source, const fs::path& directory,
                    const std::string& suffix) {
    return (directory.empty() ? source.parent_path() : directory) /
           (source.filename().string() + suffix);
}

bool writeAsts(const std::vector<fetor::SourceFile>& files,
               const fs::path& directory, std::set<fs::path>& outputs) {
    bool success = true;
    for (const auto& file : files) {
        try {
            writeGraph(*file.tree, outputPath(file.name, directory, ".ast.dot"),
                       outputs);
        } catch (const std::exception& error) {
            std::cerr << error.what() << '\n';
            success = false;
        }
    }
    return success;
}

fs::path callGraphPath(const fetor::AnalysisResult& analysis,
                       const fs::path& outputDirectory) {
    if (!outputDirectory.empty()) return outputDirectory / "calls.dot";
    for (const auto& file : analysis.files)
        for (const auto& function : file.tree->functions)
            if (function->name == "main" && function->body)
                return fs::path(file.name).parent_path() / "calls.dot";
    return fs::path(analysis.files.front().name).parent_path() / "calls.dot";
}

bool writeGraphs(const fetor::AnalysisResult& analysis,
                 const fs::path& outputDirectory, std::set<fs::path>& outputs) {
    bool success = true;
    for (const auto& graph : analysis.functions) {
        try {
            writeGraph(graph,
                       outputPath(graph.sourceName, outputDirectory,
                                  "." + graph.function->name + ".dot"),
                       outputs);
        } catch (const std::exception& error) {
            std::cerr << error.what() << '\n';
            success = false;
        }
    }
    if (!analysis.files.empty()) {
        try {
            writeGraph(analysis.callGraph,
                       callGraphPath(analysis, outputDirectory), outputs);
        } catch (const std::exception& error) {
            std::cerr << error.what() << '\n';
            success = false;
        }
    }
    return success;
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
        std::set<fs::path> outputs;
        for (const auto& input : options.inputs)
            outputs.insert(fs::absolute(input).lexically_normal());
        if (!options.outputDirectory.empty())
            fs::create_directories(options.outputDirectory);

        auto input = readFiles(options.inputs);
        if (options.ast) {
            const auto directory = options.outputDirectory.empty()
                                       ? fs::path("build") / "ast"
                                       : options.outputDirectory;
            const bool written = writeAsts(input.files, directory, outputs);
            return input.success && written ? 0 : 1;
        }
        auto analysis = fetor::analyze(std::move(input.files));
        printErrors(analysis.errors);
        bool success = input.success && analysis.errors.empty();
        if (!options.assemblyFile.empty() && success) {
            const auto generated = fetor::generate(analysis, options.optimize);
            if (const auto* program =
                    std::get_if<fetor::vm::Program>(&generated)) {
                const auto libraries = resolveLibraries(*program);
                outputs.insert(libraries.begin(), libraries.end());
                const auto directory =
                    fs::absolute(options.assemblyFile).parent_path();
                writeOutput(
                    options.assemblyFile, outputs, [&](std::ostream& output) {
                        for (const auto& path : libraries) {
                            auto relative = path.lexically_relative(directory);
                            output << "; fetor-library "
                                   << std::quoted(
                                          (relative.empty() ? path : relative)
                                              .generic_u8string())
                                   << '\n';
                        }
                        fetor::vm::writeAssembly(*program, output);
                    });
            } else {
                printErrors(
                    std::get<std::vector<fetor::AnalysisError>>(generated));
                success = false;
            }
        }
        if (options.assemblyFile.empty() || options.cfg) {
            if (!writeGraphs(analysis, options.outputDirectory, outputs))
                success = false;
        }
        return success ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
