#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "fetor/cfg.h"
#include "fetor/parse.h"

namespace {

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

fetor::SourceFile parse(const std::string& name, const std::string& source) {
    auto result = fetor::parse(source);
    require(result.tree && result.errors.empty(), "Cannot parse: " + source);
    return {name, std::move(result.tree)};
}

fetor::AnalysisResult analyze(const std::string& source) {
    std::vector<fetor::SourceFile> files;
    files.push_back(parse("types.fed", source));
    return fetor::analyze(std::move(files));
}

void valid(const std::string& source) {
    auto result = analyze(source);
    require(result.errors.empty(),
            "Rejected valid source: " + source +
                (result.errors.empty() ? ""
                                       : "\n" + result.errors.front().message));
}

void invalid(const std::string& source, const std::string& message) {
    auto result = analyze(source);
    for (const auto& error : result.errors)
        if (error.message.find(message) != std::string::npos) {
            require(error.sourceName == "types.fed" && error.location.line > 0,
                    "Missing source location for type error");
            return;
        }
    throw std::runtime_error("Expected error containing '" + message +
                             "' for: " + source);
}

void checkPrimitives() {
    invalid(
        "function f() as int if false then 0 elif 1 then 1 else 2 end "
        "if end function",
        "Condition must have type bool");
    invalid(
        "function f() as int if false then 0 elif true then false else "
        "2 end if end function",
        "expected int, got bool");
    for (const std::string name :
         {"bool", "byte", "int", "uint", "long", "ulong", "char", "string"})
        valid("function read() as " + name + " input() end function");
    for (const std::string body : {
             "dim x as int x = input(); x",
             "dim x as int x = input() + 5; x",
             "print(input() + 5); 0",
             "print(5 + input()); 0",
             "print((input() + input()) * 5); 0",
             "print(input() == 5); 0",
             "print(input() == \"fib\"); 0",
             "print(input() == 5 == input()); 0",
             "print(input() and true); 0",
             "if input() then 1 else 0 end if",
             "dim x as int x = input() << 1; x",
         })
        valid("function f() as int " + body + " end function");
    valid(
        "function f(x as int) as int x end function function g() as int "
        "f(input()) end function");
    for (const std::string body :
         {"print(input()); 0", "input(); 0", "print(-input()); 0",
          "print(input() == input()); 0",
          "print(input() == input() == true); 0", "print(input() << 1); 0",
          "print(1 << input()); 0"})
        invalid("function f() as int " + body + " end function",
                "Cannot infer type of input");
    invalid("function f() as Record input() end function",
            "only builtin scalar");
    invalid("function f() as int dim x as bool x = input() + 5; 0 end function",
            "Invalid operand types");
    const auto printCall = analyze(
        "function value() as int function main() as int print(value()); 0 end "
        "function");
    require(printCall.errors.empty() &&
                printCall.callGraph.edges.count({"main", "value"}) == 1,
            "Print operands must contribute calls to the call graph");
    for (const std::string name :
         {"bool", "byte", "int", "uint", "long", "ulong", "char", "string"})
        valid("function f(x as " + name +
              ") as int print(x, false); print(x, true); 0 end function");
    valid("function f(x as int()) as int print(x); 0 end function");
    invalid("function f(x as Record) as int print(x); 0 end function",
            "Printing is not yet supported");
    valid("function f(x as int()) as int print(x, false); 0 end function");
    invalid("function f() as int print(1, 0); 0 end function",
            "expected bool, got int");
    valid("function f() as int print(1, input()); 0 end function");
    for (const std::string name : {"bool", "byte", "int", "uint", "long",
                                   "ulong", "char", "string", "Record"})
        valid("function identity(x as " + name + ") as " + name +
              " x end function");
    for (const std::string expression : {
             "1",
             "0x10",
             "0b11",
             "+1",
             "-1",
             "~1",
             "1 + 2 + 3",
             "1 - 2 - 3",
             "2 * 3",
             "4 / 2",
             "4 // 2",
             "5 % 2",
             "1 & 2",
             "1 | 2",
             "1 ^ 2",
             "1 << 2",
             "8 >> 1",
         })
        valid("function f() as int " + expression + " end function");
    for (const std::string expression : {
             "true",
             "!false",
             "true and false",
             "false or true",
             "1 == 2",
             "1 != 2",
             "1 < 2",
             "1 <= 2",
             "1 > 2",
             "1 >= 2",
             "'a' < 'b'",
             "\"a\" == \"b\"",
         })
        valid("function f() as bool " + expression + " end function");
    valid("function f() as char 'x' end function");
    valid("function f() as string \"text\" end function");
    valid("function f(a as long, b as long) as long a + b end function");
    valid(
        "function f(a as byte, shift as int) as byte a << shift end function");
    valid("function f() as long 1 end function");
    invalid("function f() as int true end function", "expected int, got bool");
    invalid("function f() as int 'a' end function", "expected int, got char");
    invalid("function f() as int \"text\" end function",
            "expected int, got string");
    valid("function f(x as long) as long x + 1 end function");
    invalid("function f() as string \"a\" + \"b\" end function",
            "Invalid operand types");
    invalid("function f() as int 1 + true end function",
            "Invalid operand types");
    invalid("function f() as int -true end function", "Invalid operand");
    invalid("function f() as bool !1 end function", "Invalid operand");
    invalid("function f() as bool 1 and 2 end function",
            "Invalid operand types");
    invalid("function f() as int 1 << true end function",
            "Invalid operand types");
    invalid("function f() as bool 1 < 2 < 3 end function",
            "Invalid operand types");
}

void checkAssignmentsAndConditions() {
    valid("function f() as int dim x, y as int x = y = 2; x end function");
    valid(
        "function f(a as int, b as int, c as int) as int a = (b = c); a end "
        "function");
    invalid(
        "function f(a as int, b as int, c as int) as int (a = b) = c; a end "
        "function",
        "Assignment target");
    invalid(
        "function f(a as int, b as int, c as int) as int ((a = b)) = c; a end "
        "function",
        "Assignment target");
    valid(
        "function f(flag as bool) as int if flag then 1 else 0 end if end "
        "function");
    valid("function f(flag as bool) as int while flag 1 wend 0 end function");
    valid("function f(flag as bool) as int do 1 loop until flag end function");
    invalid("function f() as int dim x as int x = true; x end function",
            "Type mismatch in assignment");
    invalid("function f() as int 1 = 2; 0 end function", "Assignment target");
    invalid(
        "function value() as int function f() as int value() = 2; 0 end "
        "function",
        "Assignment target");
    invalid("function f() as int dim x as int (x + 1) = 2; x end function",
            "Assignment target");
    invalid("function f() as int if 1 then 1 else 2 end if end function",
            "Condition must have type bool");
    invalid("function f() as int while 1 2 wend 0 end function",
            "Condition must have type bool");
    invalid("function f() as int do 1 loop while 2 end function",
            "Condition must have type bool");
    invalid(
        "function f(flag as bool) as int if flag then 1 else \"bad\" end if "
        "end function",
        "function result");
    invalid(
        "function f() as int if true then 1 else 2 end if dim x as int x = "
        "false; end function",
        "Type mismatch in assignment");
    invalid("function f() as int missing end function",
            "Unknown variable 'missing'");
    invalid("function f(x as int) as int dim x as int x end function",
            "Duplicate local name");
    invalid("function f() as int dim x, x as int x end function",
            "Duplicate local name");
    invalid("function f(x as int, x as int) as int x end function",
            "Duplicate parameter name");
}

void checkCallsAndSignatures() {
    valid(
        "function f() as int g(1) end function function g(x as int) as int x "
        "end function");
    valid(
        "function f(n as int) as int if n <= 0 then 0 end if f(n - 1) end "
        "function");
    valid(
        "function g(x as int) as int function g(value as int) as int value end "
        "function function f() as int g(1) end function");
    valid(
        "function external(x as int) as bool function f() as bool external(1) "
        "end function");
    invalid("function f() as int missing() end function",
            "Unknown function 'missing'");
    invalid("function g(x as int) as int function f() as int g() end function",
            "expects 1 arguments, got 0");
    invalid(
        "function g(x as int) as int function f() as int g(1, 2) end function",
        "expects 1 arguments, got 2");
    invalid(
        "function g(x as int) as int function f() as int g(false) end function",
        "Type mismatch in argument 1");
    invalid("function f() as int dim x as int x() end function",
            "Cannot index a value of type int");
    invalid("function g() as int function g() as bool",
            "Conflicting declaration");
    invalid("function g(x as int) as int function g(x as bool) as int",
            "Conflicting declaration");
    invalid(
        "function g() as int 1 end function function g() as int 2 end function",
        "Duplicate definition");
    invalid("function g(x as int, x as int) as int",
            "Duplicate parameter name");
    invalid("function g() as int function f() as int g end function",
            "Unknown variable 'g'");
}

void checkArrays() {
    valid("function f() as int() array(3) end function");
    valid(
        "function f() as int dim a as int(,) a = array(3, 4); a(0, 0) end "
        "function");
    valid(
        "function f() as int dim a as int()() a = array(2); a(0) = array(3); "
        "a(0)(0) end function");
    valid(
        "function take(a as int()) as int function f() as int take(array(4)) "
        "end function");
    valid(
        "function array(x as int) as int x end function function f() as int "
        "array(3) end function");
    invalid("function f() as int() array() end function",
            "at least one dimension");
    invalid("function f() as int() array(true) end function",
            "size must be an integer");
    invalid("function f() as int(,) array(3) end function", "dimension count");
    invalid("function f() as int array(3) end function", "array type context");
    invalid("function f() as int print(array(3)); 0 end function",
            "Cannot infer type of array");
    valid("function f(data as int()) as int data(0) = 2; data(0) end function");
    valid("function f(data as int(,)) as int data(0, 1) end function");
    valid("function f(data as int()(,)) as int data(0, 1)(2) end function");
    valid("function f(data as int()) as int() data end function");
    valid("function get() as int() function f() as int get()(0) end function");
    invalid("function f(data as int()) as int data(true) end function",
            "Array index must be an integer");
    invalid("function f(data as int()) as int data() end function",
            "Array expects 1 indices, got 0");
    invalid("function f(data as int(,)) as int data(0) end function",
            "Array expects 2 indices, got 1");
    invalid("function f(data as int()) as int data(0, 1) end function",
            "Array expects 1 indices, got 2");
    invalid("function f(data as int()) as int data(0) = false; 0 end function",
            "Type mismatch in assignment");
    invalid("function f(data as int()) as int data end function",
            "expected int, got int()");
    invalid(
        "function f(data as int(), other as int(,)) as int data = other; 0 end "
        "function",
        "Type mismatch in assignment");
    invalid("function f(data as int()) as bool data == data end function",
            "Invalid operand types");
}

void checkTypedOperations() {
    auto result = analyze(
        "function get() as int() function f() as int get()(0) end function");
    require(result.errors.empty() && result.functions.size() == 1,
            "Cannot analyze returned arrays");
    const auto& graph = result.functions.at(0);
    const auto& value =
        *std::get<fetor::Return>(graph.blocks.at(graph.entry).terminator).value;
    const auto& index = std::get<fetor::IndexOp>(value.data);
    require(value.type.isScalar(fetor::TypeKind::Int),
            "An index result must carry its element type");
    const auto& call = *index.base;
    require(call.type.arrayRanks == std::vector<std::size_t>{1},
            "A function call must carry its declared array result type");
    const auto& invocation = std::get<fetor::CallOp>(call.data);
    require(invocation.function == "get" && invocation.arguments.empty(),
            "A call must name its function without an untyped value node");
    require(result.callGraph.edges.count({"f", "get"}) == 1,
            "Calls nested inside index results must enter the call graph");
}

void checkIntegerConversions() {
    using K = fetor::TypeKind;
    const std::vector<K> kinds{K::Byte, K::Int, K::UInt, K::Long, K::ULong};
    const K common[5][5] = {{K::Int, K::Int, K::UInt, K::Long, K::ULong},
                            {K::Int, K::Int, K::UInt, K::Long, K::ULong},
                            {K::UInt, K::UInt, K::UInt, K::Long, K::ULong},
                            {K::Long, K::Long, K::Long, K::Long, K::ULong},
                            {K::ULong, K::ULong, K::ULong, K::ULong, K::ULong}};
    for (std::size_t i = 0; i < kinds.size(); ++i)
        for (std::size_t j = 0; j < kinds.size(); ++j) {
            const auto type = fetor::Type{common[i][j]};
            auto result = analyze(std::string("function f(a as ") +
                                  fetor::spelling(kinds[i]) + ", b as " +
                                  fetor::spelling(kinds[j]) + ") as " +
                                  type.toString() + " a + b end function");
            require(result.errors.empty(),
                    "Mixed integer arithmetic must be valid");
            const auto& graph = result.functions.at(0);
            const auto& value = *std::get<fetor::Return>(
                                     graph.blocks.at(graph.entry).terminator)
                                     .value;
            const auto& addition = std::get<fetor::ChainOp>(value.data);
            require(value.type == type && addition.first->type == type &&
                        addition.second->type == type,
                    "Arithmetic must contain explicit conversions to the "
                    "common type");
        }
    valid(
        "function narrow(x as long) as byte x end function function f() as "
        "uint narrow(-1) end function");
    valid("function f() as int dim x as uint x = -1; x end function");
    valid("function f(x as byte, n as ulong) as int x << n end function");
    invalid("function f(x as int()) as uint() x end function", "Type mismatch");
    invalid("function f(x as int) as bool x == true end function",
            "Invalid operand types");
}

void checkFilesAndRecovery() {
    std::vector<fetor::SourceFile> files;
    files.push_back(
        parse("caller.fed", "function main() as int helper(2) end function"));
    files.push_back(parse(
        "helper.fed", "function helper(x as int) as int x + 1 end function"));
    files.push_back(parse(
        "bad.fed", "\nfunction bad() as int\n    \"wrong\"\nend function"));
    auto result = fetor::analyze(std::move(files));
    require(
        result.errors.size() == 1 && result.functions.size() == 2,
        "A type error must not prevent analysis of other functions and files");
    require(result.errors[0].sourceName == "bad.fed" &&
                result.errors[0].location.line == 3 &&
                result.errors[0].location.column == 4,
            "A result type error must point to the offending expression");
    require(result.callGraph.edges.count({"main", "helper"}) == 1,
            "Forward calls across files must resolve signatures");
}

void checkUndefinedLiteral() {
    auto source = parse("internal.fed", "function f() as int 1 end function");
    auto* result = dynamic_cast<fetor::Result*>(
        source.tree->functions.at(0)->body->statements.at(0).get());
    require(result != nullptr, "Missing result expression");
    std::get<fetor::LiteralExpr>(result->value->data).type =
        fetor::TypeKind::Undefined;
    std::vector<fetor::SourceFile> files;
    files.push_back(std::move(source));
    const auto analysis = fetor::analyze(std::move(files));
    require(analysis.functions.empty() && analysis.errors.size() == 1 &&
                analysis.errors[0].message == "Literal type is undefined",
            "An unclassified literal must not acquire a user-defined type");
}

}  // namespace

int main() {
    try {
        checkPrimitives();
        checkAssignmentsAndConditions();
        checkCallsAndSignatures();
        checkArrays();
        checkTypedOperations();
        checkIntegerConversions();
        checkFilesAndRecovery();
        checkUndefinedLiteral();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
