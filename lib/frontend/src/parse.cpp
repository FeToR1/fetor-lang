#include "fetor/parse.h"

#include <exception>
#include <utility>

#include "FETORLexer.h"
#include "FETORParser.h"
#include "antlr4-runtime.h"
#include "tree_builder.h"

namespace fetor {
namespace {

class ErrorCollector : public antlr4::BaseErrorListener {
   public:
    std::vector<ParseError> errors;

    void syntaxError(antlr4::Recognizer*, antlr4::Token*, std::size_t line,
                     std::size_t column, const std::string& message,
                     std::exception_ptr) override {
        errors.push_back({line, column, message});
    }
};

}  // namespace

ParseResult parse(const std::string& source) {
    antlr4::ANTLRInputStream input;
    try {
        input.load(source);
    } catch (const antlr4::IllegalArgumentException&) {
        ParseResult result;
        result.errors.push_back({1, 0, "Invalid UTF-8 input"});
        return result;
    }
    FETORLexer lexer(&input);
    ErrorCollector listener;
    lexer.removeErrorListeners();
    lexer.addErrorListener(&listener);

    antlr4::CommonTokenStream tokens(&lexer);
    FETORParser parser(&tokens);
    parser.removeErrorListeners();
    parser.addErrorListener(&listener);
    auto* parsed = parser.program();

    ParseResult result;
    result.errors = std::move(listener.errors);
    if (result.errors.empty()) {
        try {
            result.tree = detail::buildTree(parsed);
        } catch (const ParseError& error) {
            result.errors.push_back(error);
        }
    }
    return result;
}

}  // namespace fetor
