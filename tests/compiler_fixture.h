#pragma once

#include <initializer_list>
#include <sstream>
#include <utility>

#include "check.h"
#include "fetor/codegen.h"
#include "fetor/parse.h"
#include "source_fixture.h"

namespace fetor::test {

inline SourceFile parseSource(std::string name, const std::string& source) {
    auto parsed = parse(source);
    require(parsed.tree && parsed.errors.empty(), "Cannot parse " + name);
    return {std::move(name), std::move(parsed.tree)};
}

inline SourceFile parseFile(const char* name) {
    return parseSource(name, readSource(name));
}

inline AnalysisResult analyzeFiles(std::initializer_list<const char*> names) {
    std::vector<SourceFile> files;
    for (const auto* name : names)
        files.push_back(parseFile(name));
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
