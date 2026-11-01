#include <iostream>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "fetor/parse.h"

namespace {

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

void checkTypes() {
    using K = fetor::TypeKind;
    for (const auto& [name, kind] :
         std::vector<std::pair<std::string, K>>{{"bool", K::Bool},
                                                {"byte", K::Byte},
                                                {"int", K::Int},
                                                {"uint", K::UInt},
                                                {"long", K::Long},
                                                {"ulong", K::ULong},
                                                {"char", K::Char},
                                                {"string", K::String}}) {
        auto parsed =
            fetor::parse("function identity(x as " + name + ") as " + name);
        require(parsed.tree && parsed.errors.empty(),
                "Cannot parse type " + name);
        const auto& function = *parsed.tree->functions.at(0);
        require(!function.body, "A declaration must not acquire a body");
        require(function.returnType.isScalar(kind) &&
                    function.returnType.toString() == name,
                "Incorrect result type " + name);
        require(function.parameters.at(0).type.isScalar(kind) &&
                    function.parameters.at(0).type.toString() == name,
                "Incorrect parameter type " + name);
    }

    for (const auto* name : {"Record", "Custom", "Undefined"}) {
        auto parsed = fetor::parse(std::string("function identity(x as ") +
                                   name + ") as " + name);
        require(parsed.tree && parsed.errors.empty(),
                "Cannot parse a named type");
        require(parsed.tree->functions.at(0)->returnType ==
                        fetor::Type{std::string(name)} &&
                    parsed.tree->functions.at(0)->returnType.toString() == name,
                "A named type must preserve its name");
    }
    require(
        fetor::Type{"Undefined"} != fetor::Type{} &&
            fetor::Type{"int"} != fetor::Type{K::Int} &&
            fetor::Type{"Record"} != fetor::Type{"Other"},
        "Named types must stay distinct from builtins and the unknown state");
    bool rejected = false;
    try {
        fetor::Type empty{std::string{}};
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    require(rejected, "A named type must not have an empty name");
    static_assert(!std::is_constructible_v<fetor::Type, K, std::string>);

    auto arrays = fetor::parse("function arrays(x as int()(,)) as string()");
    require(arrays.tree && arrays.errors.empty(), "Cannot parse array types");
    const auto& function = *arrays.tree->functions.at(0);
    require(function.parameters.at(0).type.elementType().elementType().isScalar(
                fetor::TypeKind::Int) &&
                function.parameters.at(0).type.arrayRanks ==
                    std::vector<std::size_t>{1, 2},
            "Incorrect nested array parameter type");
    require(
        function.returnType.elementType().isScalar(fetor::TypeKind::String) &&
            function.returnType.arrayRanks == std::vector<std::size_t>{1},
        "Incorrect array result type");

    auto body = fetor::parse(
        "function choose(x as int, flag as bool) as int "
        "dim a, b as int "
        "if flag then a = x; else b = x; end if "
        "if flag then a = 1; end if "
        "end function");
    require(body.tree && body.errors.empty(),
            "Typed bodies and optional else must parse");
    require(body.tree->functions.at(0)->body != nullptr,
            "Missing function body");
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
        require(!parsed.tree && !parsed.errors.empty(),
                "Accepted invalid source: " + source);
        require(parsed.errors.front().line > 0,
                "Missing syntax error location");
    }
}

void checkLiteralKinds() {
    using K = fetor::TypeKind;
    for (const auto& [text, kind] : std::vector<std::pair<std::string, K>>{
             {"true", K::Bool},
             {"false", K::Bool},
             {"'x'", K::Char},
             {"\"text\"", K::String},
             {"12", K::Int},
             {"0x12", K::Int},
             {"0b10", K::Int},
             {"2147483648", K::Long},
             {"0xffffffff", K::UInt},
             {"0x100000000", K::Long},
             {"0xffffffffffffffff", K::ULong},
             {"42U", K::UInt},
             {"42l", K::Long},
             {"42uL", K::ULong},
             {"42Lu", K::ULong},
             {"4294967296U", K::ULong},
             {"18446744073709551615UL", K::ULong}}) {
        auto parsed = fetor::parse("function literal() as " +
                                   fetor::Type{kind}.toString() + " " + text +
                                   " end function");
        require(parsed.tree && parsed.errors.empty(),
                "Cannot parse literal " + text);
        const auto* result = dynamic_cast<const fetor::Result*>(
            parsed.tree->functions.at(0)->body->statements.at(0).get());
        require(
            result &&
                std::get<fetor::LiteralExpr>(result->value->data).type == kind,
            "The frontend must classify literal " + text);
    }
    for (const auto* text : {"9223372036854775808", "18446744073709551616U",
                             "0x10000000000000000", "1UU", "1LLL"}) {
        auto parsed = fetor::parse(std::string("function f() as int\n    ") +
                                   text + "\nend function");
        require(
            !parsed.tree && !parsed.errors.empty() &&
                parsed.errors.front().line == 2,
            std::string("Invalid integer must report its source location: ") +
                text);
    }
}

}  // namespace

int main() {
    try {
        checkTypes();
        checkLiteralKinds();
        checkMissingTypes();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
