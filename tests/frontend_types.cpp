#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include "fetor/parse.h"

namespace {

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

void checkTypes() {
    for (const std::string name :
         {"bool", "byte", "int", "uint", "long", "ulong", "char", "string", "Custom"}) {
        auto parsed = fetor::parse("function identity(x as " + name + ") as " + name);
        require(parsed.tree && parsed.errors.empty(), "Cannot parse type " + name);
        const auto& function = *parsed.tree->functions.at(0);
        require(!function.body, "A declaration must not acquire a body");
        require(function.returnType.name == name, "Incorrect result type " + name);
        require(function.parameters.at(0).type.name == name,
                "Incorrect parameter type " + name);
    }

    auto arrays = fetor::parse("function arrays(x as int()(,)) as string()");
    require(arrays.tree && arrays.errors.empty(), "Cannot parse array types");
    const auto& function = *arrays.tree->functions.at(0);
    require(function.parameters.at(0).type.name == "int" &&
                function.parameters.at(0).type.ranks == std::vector<std::size_t>{1, 2},
            "Incorrect nested array parameter type");
    require(function.returnType.name == "string" &&
                function.returnType.ranks == std::vector<std::size_t>{1},
            "Incorrect array result type");

    auto body = fetor::parse(
        "function choose(x as int, flag as bool) as int "
        "dim a, b as int "
        "if flag then a = x; else b = x; end if "
        "if flag then a = 1; end if "
        "end function");
    require(body.tree && body.errors.empty(), "Typed bodies and optional else must parse");
    require(body.tree->functions.at(0)->body != nullptr, "Missing function body");
}

void checkMissingTypes() {
    for (const std::string source : {
             "function f()",
             "function f() end function",
             "function f(x) as int",
             "function f(x as int, y) as int",
             "function f(x as int)",
             "function f() as end function",
             "function f() as int dim x end function",
             "function f() as int dim x as end function",
             "function f() as int dim as int end function",
         }) {
        auto parsed = fetor::parse(source);
        require(!parsed.tree && !parsed.errors.empty(), "Accepted invalid source: " + source);
        require(parsed.errors.front().line > 0, "Missing syntax error location");
    }
}

}  // namespace

int main() {
    try {
        checkTypes();
        checkMissingTypes();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
