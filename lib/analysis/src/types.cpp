#include "types.h"

#include <algorithm>
#include <filesystem>
#include <optional>
#include <string_view>
#include <utility>

#include "classes.h"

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
    const auto sameType = [&](const Type& a, const Type& b) {
        const bool parameter = left.isTypeParameter(a);
        return parameter == right.isTypeParameter(b) && (parameter || a == b);
    };
    if (!sameType(left.returnType, right.returnType) ||
        left.parameters.size() != right.parameters.size())
        return false;
    if (left.external.has_value() != right.external.has_value()) return false;
    if (left.external) {
        if (left.external->typeParameter.has_value() !=
            right.external->typeParameter.has_value())
            return false;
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
        if (!sameType(a.type, b.type) ||
            a.defaultValue.has_value() != b.defaultValue.has_value())
            return false;
        if (a.defaultValue &&
            a.defaultValue->spelling != b.defaultValue->spelling)
            return false;
    }
    return true;
}

template <typename Reject>
void checkExternal(const ExternalFunction& external, Reject reject) {
    constexpr std::string_view letters =
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_";
    if (external.symbol.empty() ||
        letters.find(external.symbol.front()) == std::string_view::npos ||
        external.symbol.find_first_not_of(std::string(letters) +
                                          "0123456789") != std::string::npos)
        reject("Invalid external ASM symbol");
    if (external.library.empty() ||
        external.library.find_first_of("\r\n,") != std::string::npos ||
        external.library.find('\0') != std::string::npos)
        reject("Invalid ASM library path");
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
                const Functions& functions, Classes& classes,
                FunctionTypes& types, std::vector<AnalysisError>& errors,
                Type owner = {})
        : function_(function),
          sourceName_(sourceName),
          functions_(functions),
          classes_(classes),
          owner_(std::move(owner)),
          checked_(types),
          types_(types.expressions),
          declarations_(types.declarations),
          conversions_(types.conversions),
          visible_(types.visible),
          errors_(errors) {}

    std::vector<LocalId> check(const Block* body, const Expression* baseCall) {
        scopeNames_.emplace_back();
        std::vector<LocalId> parameters;
        for (const auto& parameter : function_.parameters) {
            const auto id = nextLocalId_++;
            declareLocal(parameter.name,
                         Value{parameter.type,
                               Value::Variable{id, !parameter.isReceiver}});
            if (parameter.isReceiver) receiverId_ = id;
            parameters.push_back(id);
        }
        if (baseCall) {
            visible_[baseCall] = parameters;
            infer(*baseCall);
        }
        if (body) checkStatements(*body);
        for (const auto& [expression, name] : contextual_) {
            const auto found = types_.find(expression);
            if (found == types_.end() || found->second.type == Type{})
                error(*expression,
                      "Cannot infer type of " + name +
                          "(): provide a typed context or an explicit type");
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
        if (function_.isConstructor()) {
            error(*result.value, "A constructor cannot return a value");
            return;
        }
        expect(*result.value, infer(*result.value, &function_.returnType),
               function_.returnType, "function result");
    }
    void visit(const Expression& expression) override { infer(expression); }
    void visit(const Declaration& declaration) override {
        const auto type = classes_
                              .resolveTypeRef(declaration.type, owner_,
                                              sourceName_, declaration.location)
                              .value_or(Type{});
        checked_.localTypes.emplace(&declaration, type);
        auto& bindings = declarations_[&declaration];
        for (const auto& name : declaration.names) {
            const auto id = nextLocalId_++;
            if (declareLocal(name, Value{type, Value::Variable{id}}))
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
    Classes& classes_;
    Type owner_;
    FunctionTypes& checked_;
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
    std::optional<LocalId> receiverId_;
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
        if (actual && actual->type.isIntegerScalar() &&
            expected.isIntegerScalar()) {
            if (actual->type != expected)
                conversions_.insert_or_assign(&expression, expected);
            return;
        }
        if (actual && actual->type != Type{} && actual->type != expected &&
            !classes_.converts(actual->type, expected))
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
    void checkArguments(const Arguments& arguments, const Function& function,
                        std::size_t skip, const Expression& expression,
                        const Type* typeArgument = nullptr) {
        const auto begin = function.parameters.begin() + skip;
        const auto firstOptional = std::find_if(
            begin, function.parameters.end(),
            [](const Parameter& p) { return p.defaultValue.has_value(); });
        const auto required = static_cast<std::size_t>(firstOptional - begin);
        const auto total = function.parameters.size() - skip;
        const auto& name =
            function.displayName.empty() ? function.name : function.displayName;
        if (arguments.size() < required || arguments.size() > total)
            error(
                expression,
                "'" + name + "' expects " + std::to_string(required) +
                    (required == total ? "" : " to " + std::to_string(total)) +
                    " arguments, got " + std::to_string(arguments.size()));
        for (std::size_t i = 0; i < arguments.size(); ++i) {
            const auto* type =
                i < total ? &function.parameters[i + skip].type : nullptr;
            if (type && function.isTypeParameter(*type)) type = typeArgument;
            const auto actual = infer(*arguments[i], type);
            if (type)
                expect(
                    *arguments[i], actual, *type,
                    "argument " + std::to_string(i + 1) + " of '" + name + "'");
        }
    }

    Checked inferExternalCall(const Function& function, const ApplyExpr& apply,
                              const Expression& expression,
                              const Type* expected) {
        const bool returnsTypeParameter =
            function.isTypeParameter(function.returnType);
        std::optional<Type> type;
        if (apply.typeArgument) {
            type = classes_.resolveTypeRef(*apply.typeArgument, owner_,
                                           sourceName_, expression.location);
            if (!type) return std::nullopt;
        } else {
            bool unresolvedArgument = false;
            const auto count =
                std::min(apply.arguments.size(), function.parameters.size());
            for (std::size_t i = 0; i < count; ++i) {
                if (!function.isTypeParameter(function.parameters[i].type))
                    continue;
                const auto actual = infer(*apply.arguments[i]);
                if (!actual) return std::nullopt;
                if (actual->type == Type{}) {
                    unresolvedArgument = true;
                    continue;
                }
                if (type && *type != actual->type) {
                    error(expression,
                          "Conflicting type arguments inferred for '" +
                              function.name + "'");
                    return std::nullopt;
                }
                type = actual->type;
            }
            if (!type && returnsTypeParameter && expected &&
                *expected != Type{})
                type = *expected;
            if (!type) {
                checkArguments(apply.arguments, function, 0, expression);
                // An unresolved argument already tracks its own diagnostic.
                if (!unresolvedArgument)
                    contextual_.emplace(&expression, function.name);
                return Value{};
            }
        }
        auto element = *type;
        element.arrayRanks.clear();
        if (!element.isBuiltinScalar()) {
            error(expression, "'" + function.name +
                                  "' requires a built-in scalar type or an "
                                  "array of one");
            return std::nullopt;
        }
        checkArguments(apply.arguments, function, 0, expression, &*type);
        const auto result = returnsTypeParameter ? *type : function.returnType;
        return Value{result, Value::Call{&function, {}, std::move(type)}};
    }

    Checked infer(const NewExpr& creation, const Expression& expression,
                  const Type* expected) {
        auto type = expected ? *expected : Type{};
        if (creation.type) {
            const auto named = classes_.resolveTypeRef(
                *creation.type, owner_, sourceName_, expression.location);
            if (!named) return std::nullopt;
            type = *named;
        }
        if (!creation.type && type == Type{}) {
            contextual_.emplace(&expression, "new");
            return Value{};
        }
        if (type.isArray()) {
            for (const auto& dimension : creation.arguments) {
                const auto size = infer(*dimension);
                if (size && size->type != Type{} &&
                    !size->type.isIntegerScalar())
                    error(*dimension, "Array size must be an integer");
            }
            if (type.outerRank() != creation.arguments.size())
                error(expression,
                      "Array dimension count does not match its type");
            return Value{type, Value::ArrayCreation{}};
        }
        if (!type.isObject()) {
            error(expression, "new requires an array or class type");
            return std::nullopt;
        }
        const auto* concrete =
            classes_.resolve(type, sourceName_, expression.location);
        if (!concrete) return std::nullopt;
        checkArguments(creation.arguments, *concrete->constructor, 1,
                       expression);
        return Value{type, Value::ObjectCreation{concrete->constructor}};
    }

    Checked infer(const BaseExpr& base, const Expression& expression,
                  const Type*) {
        const auto* concrete =
            classes_.resolve(owner_, sourceName_, expression.location);
        if (!concrete || !concrete->parent) return std::nullopt;
        const auto* constructor = concrete->parent->constructor;
        checkArguments(base.arguments, *constructor, 1, expression);
        return Value{constructor->returnType,
                     Value::BaseCall{constructor, receiverId_.value()}};
    }

    bool access(bool isPrivate, const std::string& owner,
                const std::string& name, const Expression& expression) {
        if (!isPrivate ||
            (owner_.customName() && *owner_.customName() == owner))
            return true;
        error(expression, "Member '" + name + "' is private");
        return false;
    }

    const ConcreteClass* receiver(const MemberExpr& member,
                                  const Expression& expression) {
        const auto object = infer(*member.object);
        if (!object) return nullptr;
        if (!object->type.isObject()) {
            error(expression, "Member access requires a class instance");
            return nullptr;
        }
        return classes_.resolve(object->type, sourceName_, expression.location);
    }

    Checked infer(const MemberExpr& member, const Expression& expression,
                  const Type*) {
        const auto* concrete = receiver(member, expression);
        if (!concrete) return std::nullopt;
        for (std::size_t i = 0; i < concrete->fields.size(); ++i) {
            const auto& entry = concrete->fields[i];
            if (entry.field.name != member.name) continue;
            if (!access(entry.field.isPrivate, entry.owner, member.name,
                        expression))
                return std::nullopt;
            return Value{entry.field.type, Value::Field{i}};
        }
        const auto method =
            std::find_if(concrete->methods.begin(), concrete->methods.end(),
                         [&](const ConcreteMethod& candidate) {
                             return candidate.name == member.name;
                         });
        error(expression, method == concrete->methods.end()
                              ? "Unknown member '" + member.name + "'"
                              : "Method '" + member.name + "' requires a call");
        return std::nullopt;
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
                  "Assignment target must be a writable variable, field or "
                  "array element");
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
        if (const auto* name = std::get_if<NameExpr>(&base.data);
            name && !findLocal(name->name)) {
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
            if (function.external && function.external->typeParameter)
                return inferExternalCall(function, apply, expression, expected);
            if (apply.typeArgument) {
                error(expression,
                      "'" + function.name + "' does not take a type argument");
                return std::nullopt;
            }
            checkArguments(apply.arguments, function, 0, expression);
            return Value{function.returnType, Value::Call{&function, {}, {}}};
        }
        if (apply.typeArgument) {
            error(expression,
                  "Only global external functions take type arguments");
            return std::nullopt;
        }
        if (const auto* member = std::get_if<MemberExpr>(&base.data)) {
            const auto* concrete = receiver(*member, base);
            if (!concrete) return std::nullopt;
            for (std::size_t slot = 0; slot < concrete->methods.size();
                 ++slot) {
                const auto& method = concrete->methods[slot];
                if (method.name != member->name) continue;
                if (!access(method.isPrivate, method.owner, member->name, base))
                    return std::nullopt;
                checkArguments(apply.arguments, *method.function, 1,
                               expression);
                return Value{method.function->returnType,
                             Value::Call{method.function, slot, {}}};
            }
        }
        const auto array = infer(base);
        std::vector<Checked> arguments;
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

std::vector<CheckedFunction> checkTypes(AnalysisResult& analysis) {
    const auto& files = analysis.files;
    auto& errors = analysis.errors;
    Classes classes(analysis);
    std::vector<CheckedFunction> result;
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
            if (function->external)
                checkExternal(*function->external, [&](const char* message) {
                    reject(function->location, message);
                });
            if (!function->isTypeParameter(function->returnType) &&
                !classes.validate(function->returnType, file.name,
                                  function->location))
                symbol.invalid = true;
            std::unordered_set<std::string> parameters;
            bool optional = false;
            for (const auto& parameter : function->parameters) {
                if (!function->isTypeParameter(parameter.type) &&
                    !classes.validate(parameter.type, file.name,
                                      parameter.location))
                    symbol.invalid = true;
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
    const auto check = [&](const Function& function, const std::string& source,
                           const Block* body, const Expression* baseCall,
                           const Type& owner = {}) {
        if (!body) return;
        const auto before = errors.size();
        FunctionTypes types;
        types.parameterIds = TypeChecker(function, source, functions, classes,
                                         types, errors, owner)
                                 .check(body, baseCall);
        if (errors.size() == before)
            result.push_back(
                {source, &function, body, baseCall, std::move(types)});
    };
    for (const auto& file : files) {
        if (!file.tree) continue;
        for (const auto& function : file.tree->functions)
            if (!functions.at(function->name).invalid)
                check(*function, file.name, function->body.get(), nullptr);
    }
    // A concrete method can discover more specializations while being checked.
    for (std::size_t i = 0; i < classes.bodies().size(); ++i) {
        const auto member = classes.bodies()[i];
        if (member.signature->external)
            checkExternal(
                *member.signature->external, [&](const char* message) {
                    errors.push_back(
                        {*member.source, member.signature->location, message});
                });
        check(*member.signature, *member.source, member.body, member.baseCall,
              member.owner);
    }
    classes.exportLayouts();
    return result;
}

}  // namespace fetor::detail
