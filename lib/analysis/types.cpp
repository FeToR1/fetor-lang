#include "types.h"

#include <algorithm>
#include <optional>
#include <utility>

namespace fetor::detail {
namespace {

using Value = ExpressionInfo;
using Checked = std::optional<Value>;

struct FunctionSymbol {
    const Function* signature;
    const Function* definition;
    bool invalid = false;
};
using Functions = std::unordered_map<std::string, FunctionSymbol>;

bool sameSignature(const Function& left, const Function& right) {
    if (left.returnType != right.returnType ||
        left.parameters.size() != right.parameters.size())
        return false;
    for (std::size_t i = 0; i < left.parameters.size(); ++i)
        if (left.parameters[i].type != right.parameters[i].type) return false;
    return true;
}

std::optional<Type> binaryType(BinaryOperator op, const Type& left,
                               const Type& right) {
    const bool same = left == right;
    switch (op) {
        case BinaryOperator::And:
        case BinaryOperator::Or:
            if (left.isScalar(TypeKind::Bool) && right.isScalar(TypeKind::Bool))
                return Type{TypeKind::Bool};
            break;
        case BinaryOperator::Equal:
        case BinaryOperator::NotEqual:
            if (same &&
                (left.isIntegerScalar() || left.isScalar(TypeKind::Char) ||
                 left.isScalar(TypeKind::Bool) ||
                 left.isScalar(TypeKind::String)))
                return Type{TypeKind::Bool};
            break;
        case BinaryOperator::Less:
        case BinaryOperator::LessEqual:
        case BinaryOperator::Greater:
        case BinaryOperator::GreaterEqual:
            if (same &&
                (left.isIntegerScalar() || left.isScalar(TypeKind::Char)))
                return Type{TypeKind::Bool};
            break;
        case BinaryOperator::ShiftLeft:
        case BinaryOperator::ShiftRight:
            if (left.isIntegerScalar() && right.isIntegerScalar()) return left;
            break;
        default:
            if (same && left.isIntegerScalar()) return left;
    }
    return std::nullopt;
}

class TypeChecker : public Visitor {
   public:
    TypeChecker(const Function& function, const std::string& sourceName,
                const Functions& functions, ExpressionTypes& types,
                DeclarationBindings& declarations,
                std::vector<AnalysisError>& errors)
        : function_(function),
          sourceName_(sourceName),
          functions_(functions),
          types_(types),
          declarations_(declarations),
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
        expect(*result.value, infer(*result.value), function_.returnType,
               "function result");
    }
    void visit(const Expression& expression) override { infer(expression); }
    void visit(const Print& print) override {
        const auto value = infer(*print.value);
        if (value && !value->type.isBuiltinScalar())
            error(*print.value, "Printing is not yet supported for " +
                                    value->type.toString());
    }
    void visit(const Declaration& declaration) override {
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
    std::vector<AnalysisError>& errors_;
    struct Binding {
        Value value;
        std::size_t depth;
    };
    std::unordered_map<std::string, std::vector<Binding>> locals_;
    std::vector<std::vector<std::string>> scopeNames_;
    LocalId nextLocalId_ = 0;

    void checkStatements(const Block& block) {
        for (const auto& statement : block.statements) statement->accept(*this);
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
        if (actual && actual->type != expected)
            error(expression, "Type mismatch in " + context + ": expected " +
                                  expected.toString() + ", got " +
                                  actual->type.toString());
    }
    void condition(const Expression& expression) {
        const auto value = infer(expression);
        if (value && !value->type.isScalar(TypeKind::Bool))
            error(expression, "Condition must have type bool, got " +
                                  value->type.toString());
    }
    Checked infer(const Expression& expression) {
        const auto cached = types_.find(&expression);
        if (cached != types_.end()) return cached->second;
        const auto result = inferUncached(expression);
        if (result) types_.emplace(&expression, *result);
        return result;
    }
    Checked inferUncached(const Expression& expression) {
        return std::visit(
            [&](const auto& node) { return infer(node, expression); },
            expression.data);
    }
    Checked infer(const NameExpr& name, const Expression& expression) {
        if (const auto* local = findLocal(name.name)) return *local;
        error(expression, "Unknown variable '" + name.name + "'");
        return std::nullopt;
    }
    Checked infer(const LiteralExpr& literal, const Expression& expression) {
        if (literal.type != TypeKind::Undefined)
            return Value{Type{literal.type}};
        error(expression, "Literal type is undefined");
        return std::nullopt;
    }
    Checked infer(const UnaryExpr& unary, const Expression& expression) {
        const auto operand = infer(*unary.operand);
        if (!operand) return std::nullopt;
        const auto& type = operand->type;
        if (unary.operation == UnaryOperator::Not
                ? type.isScalar(TypeKind::Bool)
                : type.isIntegerScalar())
            return Value{type};
        error(expression, std::string("Invalid operand for '") +
                              spelling(unary.operation) +
                              "': " + type.toString());
        return std::nullopt;
    }
    Checked infer(const AssignExpr& assignment, const Expression& expression) {
        const auto target = infer(*assignment.target);
        const auto value = infer(*assignment.value);
        if (target && !target->assignable())
            error(*assignment.target,
                  "Assignment target must be a variable or array element");
        if (target) expect(expression, value, target->type, "assignment");
        return target ? Checked{Value{target->type}} : std::nullopt;
    }
    Checked infer(const ChainExpr& chain, const Expression& expression) {
        auto left = infer(*chain.first);
        chain.forEachTail([&](const Expression& operand) {
            const auto right = infer(operand);
            if (!left || !right) {
                left = std::nullopt;
                return;
            }
            const auto type =
                binaryType(chain.operation, left->type, right->type);
            if (!type)
                error(expression, std::string("Invalid operand types for '") +
                                      spelling(chain.operation) +
                                      "': " + left->type.toString() + " and " +
                                      right->type.toString());
            left = type ? Checked{Value{*type}} : std::nullopt;
        });
        return left;
    }
    Checked infer(const ApplyExpr& apply, const Expression& expression) {
        const auto& base = *apply.base;
        std::vector<Checked> arguments;
        for (const auto& argument : apply.arguments)
            arguments.push_back(infer(*argument));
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
            if (arguments.size() != function.parameters.size())
                error(expression,
                      "Function '" + name->name + "' expects " +
                          std::to_string(function.parameters.size()) +
                          " arguments, got " +
                          std::to_string(arguments.size()));
            for (std::size_t i = 0;
                 i < std::min(arguments.size(), function.parameters.size());
                 ++i)
                expect(*apply.arguments[i], arguments[i],
                       function.parameters[i].type,
                       "argument " + std::to_string(i + 1) + " of '" +
                           name->name + "'");
            return Value{function.returnType};
        }
        const auto array = infer(base);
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
                               function->body ? function.get() : nullptr});
            auto& symbol = entry->second;
            if (!inserted && !sameSignature(*symbol.signature, *function)) {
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
            std::unordered_set<std::string> parameters;
            for (const auto& parameter : function->parameters)
                if (!parameters.insert(parameter.name).second) {
                    errors.push_back(
                        {file.name, parameter.location,
                         "Duplicate parameter name '" + parameter.name + "'"});
                    symbol.invalid = true;
                }
        }
    }
    for (const auto& file : files) {
        if (!file.tree) continue;
        for (const auto& function : file.tree->functions) {
            const auto errorsBefore = errors.size();
            result.parameterIds[function.get()] =
                TypeChecker(*function, file.name, functions, result.expressions,
                            result.declarations, errors)
                    .check();
            if (errors.size() != errorsBefore ||
                functions.at(function->name).invalid)
                result.invalidFunctions.insert(function.get());
        }
    }
    return result;
}

}  // namespace fetor::detail
