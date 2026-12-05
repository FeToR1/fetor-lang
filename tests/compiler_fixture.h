#pragma once

#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <sstream>
#include <utility>

#include "check.h"
#include "fetor/codegen.h"
#include "fetor/parse.h"

namespace fetor::test {

inline SourceFile parseSource(std::string name, const std::string& source) {
    auto parsed = parse(source);
    require(parsed.tree && parsed.errors.empty(), "Cannot parse " + name);
    return {std::move(name), std::move(parsed.tree)};
}

inline std::string readSource(const char* name) {
    std::ifstream input(std::filesystem::path(FETOR_TEST_ROOT) / name,
                        std::ios::binary);
    require(input.is_open(), std::string("Cannot open ") + name);
    std::ostringstream source;
    source << input.rdbuf();
    require(!input.bad(), std::string("Cannot read ") + name);
    return source.str();
}

inline AnalysisResult analyzeFiles(std::initializer_list<const char*> names) {
    std::vector<SourceFile> files;
    for (const auto* name : names)
        files.push_back(parseSource(name, readSource(name)));
    return analyze(std::move(files));
}

inline vm::Program compile(const AnalysisResult& analysis, bool optimized) {
    auto result = generate(analysis, optimized);
    if (const auto* errors = std::get_if<std::vector<AnalysisError>>(&result))
        throw std::runtime_error(errors->front().message);
    return std::get<vm::Program>(std::move(result));
}

inline std::string listing(const vm::Program& program) {
    std::ostringstream output;
    vm::writeAssembly(program, output);
    return output.str();
}

}  // namespace fetor::test
