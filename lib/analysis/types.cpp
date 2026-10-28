#include "types.h"

#include <algorithm>
#include <optional>
#include <utility>

namespace fetor::detail {
namespace {

using Value = ExpressionInfo;
using Checked = std::optional<Value>;
using Category = Value::Category;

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

std::optional<Type> binaryType(Operator op, const Type& left,
                               const Type& right) {
    const bool same = left == right;
    switch (op) {
        case Operator::And:
        case Operator::Or:
            if (left.isScalar(TypeKind::Bool) && right.isScalar(TypeKind::Bool))
                return Type{TypeKind::Bool};
            break;
        case Operator::Equal:
        case Operator::NotEqual:
            if (same &&
                (left.isIntegerScalar() || left.isScalar(TypeKind::Char) ||
                 left.isScalar(TypeKind::Bool) ||
                 left.isScalar(TypeKind::String)))
                return Type{TypeKind::Bool};
            break;
        case Operator::Less:
        case Operator::LessEqual:
        case Operator::Greater:
        case Operator::GreaterEqual:
            if (same &&
                (left.isIntegerScalar() || left.isScalar(TypeKind::Char)))
                return Type{TypeKind::Bool};
            break;
        case Operator::ShiftLeft:
        case Operator::ShiftRight:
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
                         Value{parameter.type, Category::Variable, id});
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
    void visit(const Declaration& declaration) override {
        auto& bindings = declarations_[&declaration];
        for (const auto& name : declaration.names) {
            const auto id = nextLocalId_++;
            if (declareLocal(name,
                             Value{declaration.type, Category::Variable, id}))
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
        switch (expression.kind) {
            case ExpressionKind::Name: {
                if (const auto* local = findLocal(expression.value))
                    return *local;
                error(expression,
                      "Unknown variable '" + expression.value + "'");
                return std::nullopt;
            }
            case ExpressionKind::Literal:
                if (expression.literalTypeKind == TypeKind::Undefined) {
                    error(expression, "Literal type is undefined");
                    return std::nullopt;
                }
                return Value{Type{expression.literalTypeKind}};
            case ExpressionKind::CallOrIndex:
                return callOrIndex(expression);
            case ExpressionKind::Unary: {
                const auto operand = infer(*expression.operands.at(0));
                if (!operand) return std::nullopt;
                const auto& type = operand->type;
                if (expression.operatorKind == Operator::Not
                        ? type.isScalar(TypeKind::Bool)
                        : type.isIntegerScalar())
                    return Value{type};
                error(expression, "Invalid operand for '" + expression.value +
                                      "': " + type.toString());
                return std::nullopt;
            }
            case ExpressionKind::Binary:
                return binary(expression);
        }
        return std::nullopt;
    }
    Checked callOrIndex(const Expression& expression) {
        const auto& base = *expression.operands.at(0);
        std::vector<Checked> arguments;
        for (std::size_t i = 1; i < expression.operands.size(); ++i)
            arguments.push_back(infer(*expression.operands[i]));
        if (base.kind == ExpressionKind::Name && !findLocal(base.value)) {
            const auto found = functions_.find(base.value);
            if (found == functions_.end()) {
                error(base, "Unknown function '" + base.value + "'");
                return std::nullopt;
            }
            if (found->second.invalid) {
                error(base,
                      "Invalid declarations of function '" + base.value + "'");
                return std::nullopt;
            }
            const auto& function = *found->second.signature;
            if (arguments.size() != function.parameters.size())
                error(expression,
                      "Function '" + base.value + "' expects " +
                          std::to_string(function.parameters.size()) +
                          " arguments, got " +
                          std::to_string(arguments.size()));
            for (std::size_t i = 0;
                 i < std::min(arguments.size(), function.parameters.size());
                 ++i)
                expect(*expression.operands[i + 1], arguments[i],
                       function.parameters[i].type,
                       "argument " + std::to_string(i + 1) + " of '" +
                           base.value + "'");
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
                error(*expression.operands[i + 1],
                      "Array index must be an integer, got " +
                          arguments[i]->type.toString());
        return Value{array->type.elementType(), Category::Index};
    }
    Checked binary(const Expression& expression) {
        std::vector<Checked> operands;
        for (const auto& operand : expression.operands)
            operands.push_back(infer(*operand));
        if (expression.operatorKind == Operator::Assign) {
            if (operands.front() && !operands.front()->assignable())
                error(*expression.operands.front(),
                      "Assignment target must be a variable or array element");
            if (operands.front())
                expect(expression, operands.back(), operands.front()->type,
                       "assignment");
            return operands.front() ? Checked{Value{operands.front()->type}}
                                    : std::nullopt;
        }
        auto left = operands.front();
        for (std::size_t i = 1; i < operands.size(); ++i) {
            const auto& right = operands[i];
            if (!left || !right) {
                left = std::nullopt;
                continue;
            }
            const auto type =
                binaryType(expression.operatorKind, left->type, right->type);
            if (!type)
                error(expression, "Invalid operand types for '" +
                                      expression.value +
                                      "': " + left->type.toString() + " and " +
                                      right->type.toString());
            left = type ? Checked{Value{*type}} : std::nullopt;
        }
        return left;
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
