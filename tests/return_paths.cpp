#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "fetor/cfg.h"
#include "fetor/parse.h"

namespace {

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

fetor::SourceFile parse(const std::string& name, const std::string& source) {
    auto parsed = fetor::parse(source);
    require(parsed.tree && parsed.errors.empty(), "Cannot parse: " + source);
    return {name, std::move(parsed.tree)};
}

fetor::AnalysisResult analyzeBody(const std::string& body) {
    std::vector<fetor::SourceFile> files;
    files.push_back(parse("paths.fed", "function f(flag as bool) as int " +
                                           body + " end function"));
    files.push_back(
        parse("externals.fed",
              "function work() as int function unreachable() as int"));
    return fetor::analyze(std::move(files));
}

void checkValidPaths() {
    for (const std::string body : {
             "42",
             "work(); 42",
             "if flag then 1 end if 0",
             "if flag then 1 else 0 end if",
             "if flag then 1 elif !flag then 2 else 3 end if",
             "if flag then 1 elif !flag then 2 end if 0",
             "if flag then work(); else 0 end if 1",
             "if flag then if flag then 1 else 2 end if else 3 end if",
             "if flag then 1 else 2 end if unreachable();",
             "while flag work(); wend 0",
             "while flag 1 wend 0",
             "do 1 loop while flag",
             "do 1 loop until flag",
             "do if flag then 1 else 2 end if loop until flag",
             "do work(); loop while flag 0",
             "do work(); loop until flag 0",
             "while flag break wend 0",
             "while flag while flag break wend 1 wend 0",
         }) {
        auto result = analyzeBody(body);
        require(result.errors.empty() && result.functions.size() == 1,
                "Rejected a function with complete results: " + body);
    }
}

void checkMissingResults() {
    for (const std::string body : {
             "",
             "work();",
             "dim x as int x = 1;",
             "if flag then 1 end if",
             "if flag then 1 elif !flag then 2 end if",
             "if flag then 1 elif !flag then work(); else 3 end if",
             "if flag then 1 else work(); end if",
             "if flag then work(); else 1 end if",
             "if flag then if flag then 1 end if else 2 end if",
             "while flag 1 wend",
             "while flag work(); wend",
             "while flag break wend",
             "do work(); loop while flag",
             "do work(); loop until flag",
             "do if flag then 1 end if loop until flag",
             "do if flag then break else 1 end if loop while flag",
             // Conditions are not evaluated: all CFG branches are considered
             // possible.
             "if true then 1 end if",
             "while true work(); wend",
         }) {
        auto result = analyzeBody(body);
        require(result.functions.empty() && result.errors.size() == 1,
                "Expected one missing-result error: " + body);
        require(result.errors[0].message ==
                    "Function 'f' may finish without a result",
                "Incorrect missing-result diagnostic");
    }
}

void checkDiagnosticsAndRecovery() {
    std::vector<fetor::SourceFile> files;
    files.push_back(parse("first.fed",
                          "function external() as int\n"
                          "function bad() as int\n"
                          "    discarded();\n"
                          "end function\n"
                          "function good() as int external() end function"));
    files.push_back(parse("second.fed",
                          "\n\nfunction alsoBad(flag as bool) as int\n"
                          "if flag then 1 end if\n"
                          "end function"));
    files.push_back(parse("externals.fed", "function discarded() as int"));
    auto result = fetor::analyze(std::move(files));
    require(
        result.errors.size() == 2 && result.functions.size() == 1 &&
            result.functions[0].function->name == "good",
        "Bad functions must not prevent analysis of other functions and files");
    require(
        result.errors[0].sourceName == "first.fed" &&
            result.errors[0].location.line == 2 &&
            result.errors[0].location.column == 0 &&
            result.errors[0].message.find("'bad'") != std::string::npos,
        "The error must identify the first function and its source location");
    require(result.errors[1].sourceName == "second.fed" &&
                result.errors[1].location.line == 3 &&
                result.errors[1].message.find("'alsoBad'") != std::string::npos,
            "The error must identify the second function and file");
    require(result.callGraph.functions.count("external") == 1 &&
                result.callGraph.edges.count({"good", "external"}) == 1 &&
                result.callGraph.edges.count({"bad", "discarded"}) == 0,
            "Declarations must be allowed; only valid function CFGs contribute "
            "calls");

    auto invalidBreak = analyzeBody("break");
    require(
        invalidBreak.functions.empty() && invalidBreak.errors.size() == 1 &&
            invalidBreak.errors[0].message == "break outside loop",
        "An existing CFG error must not cause an extra missing-result error");
}

}  // namespace

int main() {
    try {
        checkValidPaths();
        checkMissingResults();
        checkDiagnosticsAndRecovery();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
