#include "types.h"

#include <algorithm>
#include <filesystem>
#include <optional>
#include <string_view>
#include <utility>

namespace fetor::detail {
namespace {

using Value = ExpressionInfo;
using Checked = std::optional<Value>;

struct FunctionSymbol {
    const Function* signature;
    const Function* definition;
    const std::string* source;
    bool invalid = false;
};
using Functions = std::unordered_map<std::string, FunctionSymbol>;

bool sameSignature(const FunctionSymbol& symbol, const Function& right,
                   const std::string& rightSource) {
    const auto& left = *symbol.signature;
    if (left.returnType != right.returnType ||
        left.parameters.size() != right.parameters.size())
        return false;
    if (left.external.has_value() != right.external.has_value()) return false;
    if (left.external) {
        const auto libraryPath = [](const std::string& source,
                                    const std::string& library) {
            return (std::filesystem::u8path(source).parent_path() /
                    std::filesystem::u8path(library))
                .lexically_normal();
        };
        if (left.external->symbol != right.external->symbol ||
            libraryPath(*symbol.source, left.external->library) !=
                libraryPath(rightSource, right.external->library))
            return false;
    }
    for (std::size_t i = 0; i < left.parameters.size(); ++i) {
        const auto& a = left.parameters[i];
        const auto& b = right.parameters[i];
        if (a.type != b.type ||
            a.defaultValue.has_value() != b.defaultValue.has_value())
            return false;
        if (a.defaultValue &&
            a.defaultValue->spelling != b.defaultValue->spelling)
            return false;
    }
    return true;
}

bool isLibraryType(Type type) {
    type.arrayRanks.clear();
    return type.isInputLine() || type.isPrintArg();
}

std::optional<Type> binaryType(BinaryOperator op, const Type& left,
                               const Type& right) {
    const bool same = left == right;
    const bool integers = left.isIntegerScalar() && right.isIntegerScalar();
    switch (op) {
        case BinaryOperator::And:
        case BinaryOperator::Or:
            if (left.isScalar(TypeKind::Bool) && right.isScalar(TypeKind::Bool))
                return Type{TypeKind::Bool};
            break;
        case BinaryOperator::Equal:
        case BinaryOperator::NotEqual:
            if (integers || (same && (left.isScalar(TypeKind::Char) ||
                                      left.isScalar(TypeKind::Bool) ||
                                      left.isScalar(TypeKind::String))))
                return Type{TypeKind::Bool};
            break;
        case BinaryOperator::Less:
        case BinaryOperator::LessEqual:
        case BinaryOperator::Greater:
        case BinaryOperator::GreaterEqual:
            if (integers || (same && left.isScalar(TypeKind::Char)))
                return Type{TypeKind::Bool};
            break;
        case BinaryOperator::ShiftLeft:
        case BinaryOperator::ShiftRight:
            if (integers) return promotedInteger(left);
            break;
        default:
            if (integers) return commonInteger(left, right);
    }
    return std::nullopt;
}

class TypeChecker : public Visitor {
   public:
    TypeChecker(const Function& function, const std::string& sourceName,
                const Functions& functions, ExpressionTypes& types,
                DeclarationBindings& declarations,
                IntegerConversions& conversions, VisibleBindings& visible,
                std::vector<AnalysisError>& errors)
        : function_(function),
          sourceName_(sourceName),
          functions_(functions),
          types_(types),
          declarations_(declarations),
          conversions_(conversions),
          visible_(visible),
          errors_(errors) {}

    std::vector<LocalId> check() {
        scopeNames_.emplace_back();
        std::vector<LocalId> parameters;
        for (const auto& parameter : function_.parameters) {
            const auto id = nextLocalId_++;
            declareLocal(parameter.name,
                         Value{parameter.type, Value::Variable{id}});
            parameters.push_back(id);
        }
        if (function_.body) checkStatements(*function_.body);
        for (const auto& [expression, builtin] : contextual_) {
            const auto found = types_.find(expression);
            if (found == types_.end() || found->second.type == Type{})
                error(*expression, std::string("Cannot infer type of ") +
                                       builtin + "(): provide a typed context");
        }
        return parameters;
    }
    void visit(const Block& block) override {
        scopeNames_.emplace_back();
        checkStatements(block);
        for (const auto& name : scopeNames_.back()) {
            const auto symbol = locals_.find(name);
            symbol->second.pop_back();
            if (symbol->second.empty()) locals_.erase(symbol);
        }
        scopeNames_.pop_back();
    }
    void visit(const If& branch) override {
        condition(*branch.condition);
        branch.thenBody.accept(*this);
        if (branch.elseBody) branch.elseBody->accept(*this);
    }
    void visit(const Loop& loop) override {
        condition(*loop.condition);
        loop.body.accept(*this);
    }
    void visit(const Result& result) override {
        expect(*result.value, infer(*result.value, &function_.returnType),
               function_.returnType, "function result");
    }
    void visit(const Expression& expression) override { infer(expression); }
    void visit(const Declaration& declaration) override {
        if (isLibraryType(declaration.type))
            errors_.push_back({sourceName_, declaration.location,
                               "Library ABI types cannot be local variables"});
        auto& bindings = declarations_[&declaration];
        for (const auto& name : declaration.names) {
            const auto id = nextLocalId_++;
            if (declareLocal(name,
                             Value{declaration.type, Value::Variable{id}}))
                bindings.push_back(id);
            else
                errors_.push_back({sourceName_, declaration.location,
                                   "Duplicate local name '" + name + "'"});
        }
    }
    void visit(const Program&) override {}
    void visit(const Function&) override {}
    void visit(const Break&) override {}

   private:
    const Function& function_;
    const std::string& sourceName_;
    const Functions& functions_;
    ExpressionTypes& types_;
    DeclarationBindings& declarations_;
    IntegerConversions& conversions_;
    VisibleBindings& visible_;
    std::vector<AnalysisError>& errors_;
    struct Binding {
        Value value;
        std::size_t depth;
    };
    std::unordered_map<std::string, std::vector<Binding>> locals_;
    std::vector<std::vector<std::string>> scopeNames_;
    LocalId nextLocalId_ = 0;
    std::unordered_map<const Expression*, std::string> contextual_;

    void checkStatements(const Block& block) {
        for (const auto& statement : block.statements) {
            if (!dynamic_cast<const Declaration*>(statement.get())) {
                auto& visible = visible_[statement.get()];
                for (const auto& [name, bindings] : locals_)
                    visible.push_back(std::get<Value::Variable>(
                                          bindings.back().value.category)
                                          .id);
                std::sort(visible.begin(), visible.end());
            }
            statement->accept(*this);
        }
    }
    bool declareLocal(const std::string& name, Value value) {
        auto& bindings = locals_[name];
        if (!bindings.empty() && bindings.back().depth == scopeNames_.size())
            return false;
        bindings.push_back({std::move(value), scopeNames_.size()});
        scopeNames_.back().push_back(name);
        return true;
    }
    const Value* findLocal(const std::string& name) const {
        const auto found = locals_.find(name);
        return found == locals_.end() ? nullptr : &found->second.back().value;
    }

    void error(const Expression& expression, const std::string& message) {
        errors_.push_back({sourceName_, expression.location, message});
    }
    void expect(const Expression& expression, const Checked& actual,
                const Type& expected, const std::string& context) {
        if (actual && actual->type != Type{} && expected.isPrintArg()) {
            auto element = actual->type;
            element.arrayRanks.clear();
            if (element.isBuiltinScalar()) {
                conversions_.insert_or_assign(&expression, expected);
                return;
            }
        }
        if (actual && actual->type.isIntegerScalar() &&
            expected.isIntegerScalar()) {
            if (actual->type != expected)
                conversions_.insert_or_assign(&expression, expected);
            return;
        }
        if (actual && actual->type != Type{} && actual->type != expected)
            error(expression, "Type mismatch in " + context + ": expected " +
                                  expected.toString() + ", got " +
                                  actual->type.toString());
    }
    void condition(const Expression& expression) {
        const Type boolean{TypeKind::Bool};
        const auto value = infer(expression, &boolean);
        if (value && !value->type.isScalar(TypeKind::Bool))
            error(expression, "Condition must have type bool, got " +
                                  value->type.toString());
    }
    Checked infer(const Expression& expression,
                  const Type* expected = nullptr) {
        const auto cached = types_.find(&expression);
        if (cached != types_.end() &&
            (cached->second.type != Type{} || !expected))
            return cached->second;
        const auto result = inferUncached(expression, expected);
        if (result) types_.insert_or_assign(&expression, *result);
        return result;
    }
    Checked inferUncached(const Expression& expression, const Type* expected) {
        return std::visit(
            [&](const auto& node) { return infer(node, expression, expected); },
            expression.data);
    }
    Checked infer(const NameExpr& name, const Expression& expression,
                  const Type*) {
        if (const auto* local = findLocal(name.name)) return *local;
        error(expression, "Unknown variable '" + name.name + "'");
        return std::nullopt;
    }
    Checked infer(const LiteralExpr& literal, const Expression& expression,
                  const Type*) {
        if (literal.type != TypeKind::Undefined)
            return Value{Type{literal.type}};
        error(expression, "Literal type is undefined");
        return std::nullopt;
    }
    Checked inferArray(const ApplyExpr& array, const Expression& expression,
                       const Type* expected) {
        if (array.arguments.empty()) {
            error(expression, "array() needs at least one dimension");
            return std::nullopt;
        }
        for (const auto& dimension : array.arguments) {
            const auto size = infer(*dimension);
            if (size && size->type != Type{} && !size->type.isIntegerScalar())
                error(*dimension, "Array size must be an integer");
        }
        if (!expected || *expected == Type{}) {
            contextual_.emplace(&expression, "array");
            return Value{};
        }
        if (!expected->isArray()) {
            error(expression, "array() requires an array type context");
            return std::nullopt;
        }
        if (expected->outerRank() != array.arguments.size()) {
            error(expression, "Array dimension count does not match its type");
            return std::nullopt;
        }
        return Value{*expected, Value::ArrayCreation{}};
    }
    Checked infer(const UnaryExpr& unary, const Expression& expression,
                  const Type* expected) {
        const Type boolean{TypeKind::Bool};
        const auto operand =
            infer(*unary.operand,
                  unary.operation == UnaryOperator::Not ? &boolean : expected);
        if (!operand) return std::nullopt;
        const auto& type = operand->type;
        if (type == Type{}) return operand;
        if (unary.operation == UnaryOperator::Not
                ? type.isScalar(TypeKind::Bool)
                : type.isIntegerScalar())
            return Value{unary.operation == UnaryOperator::Not
                             ? type
                             : promotedInteger(type)};
        error(expression, std::string("Invalid operand for '") +
                              spelling(unary.operation) +
                              "': " + type.toString());
        return std::nullopt;
    }
    Checked infer(const AssignExpr& assignment, const Expression& expression,
                  const Type*) {
        const auto target = infer(*assignment.target);
        const auto value =
            infer(*assignment.value, target ? &target->type : nullptr);
        if (target && !target->assignable())
            error(*assignment.target,
                  "Assignment target must be a variable or array element");
        if (target)
            expect(*assignment.value, value, target->type, "assignment");
        return target ? Checked{Value{target->type}} : std::nullopt;
    }
    Checked combine(BinaryOperator operation, Checked left,
                    const Checked& right, const Expression& expression) {
        if (!left || !right) {
            return std::nullopt;
        }
        if (left->type == Type{} || right->type == Type{}) {
            if (isComparison(operation)) return Value{Type{TypeKind::Bool}};
            if (operation == BinaryOperator::ShiftLeft ||
                operation == BinaryOperator::ShiftRight)
                return Value{left->type};
            return Value{};
        }
        const auto type = binaryType(operation, left->type, right->type);
        if (!type)
            error(expression, std::string("Invalid operand types for '") +
                                  spelling(operation) +
                                  "': " + left->type.toString() + " and " +
                                  right->type.toString());
        return type ? Checked{Value{*type}} : std::nullopt;
    }
    Checked infer(const ChainExpr& chain, const Expression& expression,
                  const Type* expected) {
        const Type boolean{TypeKind::Bool};
        if (chain.operation == BinaryOperator::And ||
            chain.operation == BinaryOperator::Or) {
            auto left = infer(*chain.first, &boolean);
            chain.forEachTail([&](const Expression& operand) {
                left = combine(chain.operation, left, infer(operand, &boolean),
                               expression);
            });
            return left;
        }
        if (isComparison(chain.operation)) {
            auto left = infer(*chain.first);
            bool first = true;
            chain.forEachTail([&](const Expression& operand) {
                auto right =
                    infer(operand,
                          left && left->type != Type{} ? &left->type : nullptr);
                if (first && left && left->type == Type{} && right &&
                    right->type != Type{})
                    left = infer(*chain.first, &right->type);
                left = combine(chain.operation, left, right, expression);
                first = false;
            });
            return left;
        }
        if (chain.operation == BinaryOperator::ShiftLeft ||
            chain.operation == BinaryOperator::ShiftRight) {
            auto left = infer(*chain.first, expected);
            chain.forEachTail([&](const Expression& operand) {
                left =
                    combine(chain.operation, left, infer(operand), expression);
            });
            return left;
        }
        // A known operand or the surrounding context can constrain
        // inputs on either side, even when a nested arithmetic expression is
        // unresolved.
        std::vector<const Expression*> operands;
        std::vector<Checked> values;
        std::optional<Type> hint =
            expected ? std::optional<Type>{*expected} : std::nullopt;
        forEachOperand(chain, [&](const Expression& operand) {
            operands.push_back(&operand);
            auto value = infer(operand, hint ? &*hint : nullptr);
            if (!hint && value && value->type != Type{}) hint = value->type;
            values.push_back(std::move(value));
        });
        for (std::size_t i = 0; i < values.size(); ++i)
            if (values[i] && values[i]->type == Type{} && hint)
                values[i] = infer(*operands[i], &*hint);
        auto left = values.front();
        for (std::size_t i = 1; i < values.size(); ++i)
            left = combine(chain.operation, left, values[i], expression);
        return left;
    }
    Checked infer(const ApplyExpr& apply, const Expression& expression,
                  const Type* expected) {
        const auto& base = *apply.base;
        std::vector<Checked> arguments;
        if (const auto* name = std::get_if<NameExpr>(&base.data);
            name && !findLocal(name->name)) {
            if (name->name == "array" && !functions_.count(name->name))
                return inferArray(apply, expression, expected);
            const auto found = functions_.find(name->name);
            if (found == functions_.end()) {
                error(base, "Unknown function '" + name->name + "'");
                return std::nullopt;
            }
            if (found->second.invalid) {
                error(base,
                      "Invalid declarations of function '" + name->name + "'");
                return std::nullopt;
            }
            const auto& function = *found->second.signature;
            for (std::size_t i = 0; i < apply.arguments.size(); ++i)
                arguments.push_back(
                    infer(*apply.arguments[i],
                          i < function.parameters.size() &&
                                  !function.parameters[i].type.isPrintArg()
                              ? &function.parameters[i].type
                              : nullptr));
            const auto firstOptional = std::find_if(
                function.parameters.begin(), function.parameters.end(),
                [](const Parameter& p) { return p.defaultValue.has_value(); });
            const auto required = static_cast<std::size_t>(
                firstOptional - function.parameters.begin());
            if (arguments.size() < required ||
                arguments.size() > function.parameters.size())
                error(
                    expression,
                    "Function '" + name->name + "' expects " +
                        std::to_string(required) +
                        (required == function.parameters.size()
                             ? ""
                             : " to " +
                                   std::to_string(function.parameters.size())) +
                        " arguments, got " + std::to_string(arguments.size()));
            for (std::size_t i = 0;
                 i < std::min(arguments.size(), function.parameters.size());
                 ++i)
                expect(*apply.arguments[i], arguments[i],
                       function.parameters[i].type,
                       "argument " + std::to_string(i + 1) + " of '" +
                           name->name + "'");
            const Value::Call call{&function};
            if (!function.returnType.isInputLine())
                return Value{function.returnType, call};
            if (!expected || *expected == Type{} || expected->isPrintArg()) {
                contextual_.emplace(&expression, function.name);
                return Value{Type{}, call};
            }
            if (!expected->isBuiltinScalar()) {
                error(expression, "InputLine requires a scalar type context");
                return std::nullopt;
            }
            conversions_.insert_or_assign(&expression, *expected);
            return Value{*expected, call};
        }
        const auto array = infer(base);
        for (const auto& argument : apply.arguments)
            arguments.push_back(infer(*argument));
        if (!array) return std::nullopt;
        if (!array->type.isArray()) {
            error(expression,
                  "Cannot index a value of type " + array->type.toString());
            return std::nullopt;
        }
        if (arguments.size() != array->type.outerRank())
            error(expression,
                  "Array expects " + std::to_string(array->type.outerRank()) +
                      " indices, got " + std::to_string(arguments.size()));
        for (std::size_t i = 0; i < arguments.size(); ++i)
            if (arguments[i] && !arguments[i]->type.isIntegerScalar())
                error(*apply.arguments[i],
                      "Array index must be an integer, got " +
                          arguments[i]->type.toString());
        return Value{array->type.elementType(), Value::Index{}};
    }
};

}  // namespace

TypeInfo checkTypes(const std::vector<SourceFile>& files,
                    std::vector<AnalysisError>& errors) {
    TypeInfo result;
    Functions functions;
    for (const auto& file : files) {
        if (!file.tree) continue;
        for (const auto& function : file.tree->functions) {
            const auto [entry, inserted] = functions.emplace(
                function->name,
                FunctionSymbol{function.get(),
                               function->body ? function.get() : nullptr,
                               &file.name});
            auto& symbol = entry->second;
            if (!inserted && !sameSignature(symbol, *function, file.name)) {
                errors.push_back({file.name, function->location,
                                  "Conflicting declaration of function '" +
                                      function->name + "'"});
                symbol.invalid = true;
            } else if (!inserted && function->body && symbol.definition) {
                errors.push_back({file.name, function->location,
                                  "Duplicate definition of function '" +
                                      function->name + "'"});
                symbol.invalid = true;
            } else if (!inserted && function->body) {
                symbol.definition = function.get();
            }
            const auto reject = [&](SourceLocation location,
                                    std::string message) {
                errors.push_back({file.name, location, std::move(message)});
                symbol.invalid = true;
            };
            if (function->external) {
                const auto& external = *function->external;
                constexpr std::string_view letters =
                    "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_";
                if (external.symbol.empty() ||
                    letters.find(external.symbol.front()) ==
                        std::string_view::npos ||
                    external.symbol.find_first_not_of(std::string(letters) +
                                                      "0123456789") !=
                        std::string::npos)
                    reject(function->location, "Invalid external ASM symbol");
                if (external.library.empty() ||
                    external.library.find_first_of("\r\n,") !=
                        std::string::npos ||
                    external.library.find('\0') != std::string::npos)
                    reject(function->location, "Invalid ASM library path");
            }
            if (isLibraryType(function->returnType) &&
                !(function->external && function->returnType.isInputLine()))
                reject(function->location,
                       "InputLine is only allowed as an external result");
            std::unordered_set<std::string> parameters;
            bool optional = false;
            for (const auto& parameter : function->parameters) {
                if (isLibraryType(parameter.type) &&
                    !(function->external && parameter.type.isPrintArg()))
                    reject(parameter.location,
                           "PrintArg is only allowed as an external parameter");
                if (parameter.defaultValue) {
                    optional = true;
                    const Type actual{parameter.defaultValue->type};
                    if (actual != parameter.type &&
                        !(actual.isIntegerScalar() &&
                          parameter.type.isIntegerScalar()))
                        reject(parameter.location,
                               "Default value must match the parameter type");
                } else if (optional) {
                    reject(
                        parameter.location,
                        "A required parameter cannot follow a default value");
                }
                if (!parameters.insert(parameter.name).second) {
                    errors.push_back(
                        {file.name, parameter.location,
                         "Duplicate parameter name '" + parameter.name + "'"});
                    symbol.invalid = true;
                }
            }
        }
    }
    for (const auto& file : files) {
        if (!file.tree) continue;
        for (const auto& function : file.tree->functions) {
            const auto errorsBefore = errors.size();
            result.parameterIds[function.get()] =
                TypeChecker(*function, file.name, functions, result.expressions,
                            result.declarations, result.conversions,
                            result.visible, errors)
                    .check();
            if (errors.size() != errorsBefore ||
                functions.at(function->name).invalid)
                result.invalidFunctions.insert(function.get());
        }
    }
    return result;
}

}  // namespace fetor::detail
