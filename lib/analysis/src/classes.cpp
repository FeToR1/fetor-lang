#include "classes.h"

#include <algorithm>
#include <functional>
#include <utility>

namespace fetor::detail {
namespace {

bool countTypeNodes(const Type& type, std::size_t& remaining) {
    if (!remaining) return false;
    --remaining;
    return std::all_of(type.arguments().begin(), type.arguments().end(),
                       [&](const Type& argument) {
                           return countTypeNodes(argument, remaining);
                       });
}

}  // namespace

Classes::Classes(AnalysisResult& analysis) : analysis_(analysis) {
    for (const auto& file : analysis.files) {
        if (!file.tree) continue;
        for (const auto& function : file.tree->functions)
            symbols_.insert(function->name);
        for (const auto& type : file.tree->classes)
            if (!definitions_.emplace(type.name, Definition{&type, &file.name})
                     .second)
                error(file.name, type.location,
                      "Duplicate class '" + type.name + "'");
    }
    for (auto& [name, definition] : definitions_) checkDefinition(definition);

    // Check the graph of declarations before substituting type arguments.
    std::set<std::string> active, complete;
    std::function<void(Definition&)> visit = [&](Definition& definition) {
        const auto& type = *definition.syntax;
        if (!definition.valid || complete.count(type.name)) return;
        if (!active.insert(type.name).second) {
            definition.valid = false;
            error(*definition.source, type.location,
                  "Inheritance cycle involving '" + type.name + "'");
            return;
        }
        if (type.parent) {
            auto& parent = definitions_.at(*type.parent->customName());
            visit(parent);
            definition.valid = definition.valid && parent.valid;
        }
        active.erase(type.name);
        complete.insert(type.name);
    };
    for (auto& [name, definition] : definitions_) visit(definition);
    for (const auto& [name, definition] : definitions_)
        if (definition.valid && definition.syntax->parameters.empty())
            resolve(Type{name}, *definition.source,
                    definition.syntax->location);
}

void Classes::error(const std::string& source, SourceLocation location,
                    std::string message) {
    analysis_.errors.push_back({source, location, std::move(message)});
}

bool Classes::validate(const Type& type, const std::string& source,
                       SourceLocation location, const Class* scope) {
    const auto* name = type.customName();
    if (!name) return true;
    if (scope && std::find(scope->parameters.begin(), scope->parameters.end(),
                           *name) != scope->parameters.end()) {
        if (type.arguments().empty()) return true;
        error(source, location,
              "Type parameter '" + *name + "' cannot take type arguments");
        return false;
    }
    const auto found = definitions_.find(*name);
    if (found == definitions_.end()) {
        error(source, location, "Unknown class '" + *name + "'");
        return false;
    }
    const auto size = found->second.syntax->parameters.size();
    if (size != type.arguments().size()) {
        error(source, location,
              "Class '" + *name + "' expects " + std::to_string(size) +
                  " type arguments");
        return false;
    }
    bool valid = true;
    for (const auto& argument : type.arguments()) {
        if (argument.isLibraryType()) {
            error(source, location,
                  "Library ABI types cannot be type arguments");
            valid = false;
        } else {
            valid = validate(argument, source, location, scope) && valid;
        }
    }
    return valid;
}

void Classes::checkDefinition(Definition& definition) {
    const auto& type = *definition.syntax;
    const auto& source = *definition.source;
    const auto before = analysis_.errors.size();
    std::set<std::string> parameters, members;
    for (const auto& name : type.parameters)
        if (!parameters.insert(name).second)
            error(source, type.location,
                  "Duplicate type parameter '" + name + "'");
    if (type.parent) {
        const auto* name = type.parent->customName();
        if (!name || parameters.count(*name))
            error(source, type.location, "A parent must name a class");
        else
            validate(*type.parent, source, type.location, &type);
    }
    if (type.constructors.size() > 1)
        error(source, type.location,
              "Only one constructor is allowed per class");
    const auto checkParameters = [&](const std::vector<Parameter>& signature) {
        std::set<std::string> names;
        bool optional = false;
        for (const auto& parameter : signature) {
            validate(parameter.type, source, parameter.location, &type);
            if (!names.insert(parameter.name).second)
                error(source, parameter.location,
                      "Duplicate parameter '" + parameter.name + "'");
            if (parameter.defaultValue)
                optional = true;
            else if (optional)
                error(source, parameter.location,
                      "A required parameter cannot follow a default value");
        }
    };
    for (const auto& constructor : type.constructors) {
        if (constructor.baseCall && !type.parent)
            error(source, constructor.baseCall->location,
                  "No parent constructor");
        checkParameters(constructor.parameters);
    }
    for (const auto& field : type.fields) {
        if (!members.insert(field.name).second)
            error(source, field.location,
                  "Duplicate member '" + field.name + "'");
        validate(field.type, source, field.location, &type);
    }
    for (const auto& method : type.methods) {
        const auto& function = *method.function;
        if (!members.insert(function.name).second)
            error(source, function.location,
                  "Duplicate member '" + function.name + "'");
        if (!function.body && !function.external)
            error(source, function.location,
                  "Method requires a body or an ASM implementation");
        validate(function.returnType, source, function.location, &type);
        checkParameters(function.parameters);
    }
    definition.valid = analysis_.errors.size() == before;
}

std::optional<Type> Classes::resolveTypeRef(const Type& type, const Type& owner,
                                            const std::string& source,
                                            SourceLocation location) {
    const auto* scope = owner.isObject()
                            ? definitions_.at(*owner.customName()).syntax
                            : nullptr;
    if (!validate(type, source, location, scope)) return std::nullopt;
    return substitute(type, owner);
}

Type Classes::substitute(const Type& type, const Type& owner) const {
    if (!type.customName() || !owner.customName()) return type;
    const auto& parameters =
        definitions_.at(*owner.customName()).syntax->parameters;
    const auto parameter =
        std::find(parameters.begin(), parameters.end(), *type.customName());
    Type result;
    if (type.arguments().empty() && parameter != parameters.end()) {
        result = owner.arguments()[parameter - parameters.begin()];
    } else {
        std::vector<Type> arguments;
        for (const auto& argument : type.arguments())
            arguments.push_back(substitute(argument, owner));
        result = Type{*type.customName(), std::move(arguments)};
    }
    result.arrayRanks.insert(result.arrayRanks.end(), type.arrayRanks.begin(),
                             type.arrayRanks.end());
    return result;
}

const Function* Classes::addFunction(const Definition& definition,
                                     const Type& owner, std::string name,
                                     SourceLocation location,
                                     const std::vector<Parameter>& parameters,
                                     const Type& result, const Block* body,
                                     const Expression* baseCall, bool hasParent,
                                     const Function* declaration) {
    auto signature = std::make_unique<Function>(location);
    signature->displayName = owner.toString() + "." + name;
    do {
        signature->name = "__member_" + std::to_string(nextSymbol_++);
    } while (!symbols_.insert(signature->name).second);
    signature->parameters.push_back(
        {"self", owner, signature->location, {}, true});
    for (auto parameter : parameters) {
        parameter.type = substitute(parameter.type, owner);
        if (parameter.defaultValue) {
            const Type defaultType{parameter.defaultValue->type};
            if (defaultType != parameter.type &&
                !(defaultType.isIntegerScalar() &&
                  parameter.type.isIntegerScalar()))
                error(*definition.source, parameter.location,
                      "Default value must match the parameter type");
        }
        if (parameter.type.isLibraryType())
            error(*definition.source, parameter.location,
                  "Library ABI types cannot be member parameters");
        signature->parameters.push_back(std::move(parameter));
    }
    signature->returnType = substitute(result, owner);
    if (signature->returnType.isLibraryType())
        error(*definition.source, signature->location,
              "Library ABI types cannot be member results");
    if (declaration) signature->external = declaration->external;
    std::unique_ptr<Expression> implicitBaseCall;
    if (hasParent && !baseCall) {
        implicitBaseCall =
            std::make_unique<Expression>(signature->location, BaseExpr{});
        baseCall = implicitBaseCall.get();
    }
    const auto* function = signature.get();
    analysis_.memberFunctions.push_back({*definition.source,
                                         std::move(signature),
                                         std::move(implicitBaseCall)});
    bodies_.push_back({definition.source, function, body, baseCall, owner});
    return function;
}

const ConcreteClass* Classes::resolve(const Type& type,
                                      const std::string& source,
                                      SourceLocation location) {
    if (!type.isObject()) return nullptr;
    // Keep template expansion bounded if a method recursively creates new
    // types.
    constexpr std::size_t maxTypeNodes = 4096;
    auto remaining = maxTypeNodes;
    if (!countTypeNodes(type, remaining)) {
        error(source, location, "Class template expansion limit exceeded");
        return nullptr;
    }
    if (!validate(type, source, location)) return nullptr;
    const auto& definition = definitions_.at(*type.customName());
    if (!definition.valid) {
        error(source, location, "Invalid class '" + type.toString() + "'");
        return nullptr;
    }
    if (const auto found = concrete_.find(type); found != concrete_.end()) {
        if (found->second) return &*found->second;
        error(source, location, "Invalid class '" + type.toString() + "'");
        return nullptr;
    }
    constexpr std::size_t maxSpecializations = 16384;
    if (concrete_.size() >= maxSpecializations) {
        error(source, location, "Class template expansion limit exceeded");
        return nullptr;
    }
    auto& entry = concrete_[type];
    const auto& syntax = *definition.syntax;
    ConcreteClass concrete{type};
    if (syntax.parent) {
        const auto parent = substitute(*syntax.parent, type);
        concrete.parent = resolve(parent, *definition.source, syntax.location);
        if (!concrete.parent) return nullptr;
        concrete.fields = concrete.parent->fields;
        concrete.methods = concrete.parent->methods;
    }
    const auto before = analysis_.errors.size();
    const auto hasField = [&](const std::string& name) {
        return std::any_of(concrete.fields.begin(), concrete.fields.end(),
                           [&](const ConcreteField& field) {
                               return field.field.name == name;
                           });
    };
    const auto findMethod = [&](const std::string& name) {
        return std::find_if(
            concrete.methods.begin(), concrete.methods.end(),
            [&](const ConcreteMethod& method) { return method.name == name; });
    };
    for (auto field : syntax.fields) {
        if (hasField(field.name) ||
            findMethod(field.name) != concrete.methods.end())
            error(*definition.source, field.location,
                  "Field '" + field.name +
                      "' conflicts with an inherited member");
        field.type = substitute(field.type, type);
        if (field.type.isLibraryType())
            error(*definition.source, field.location,
                  "Library ABI types cannot be fields");
        concrete.fields.push_back({std::move(field), syntax.name});
    }
    for (const auto& method : syntax.methods) {
        const auto& declaration = *method.function;
        if (hasField(declaration.name)) {
            error(*definition.source, declaration.location,
                  "Method '" + declaration.name +
                      "' conflicts with an inherited field");
            continue;
        }
        const auto* function = addFunction(
            definition, type, declaration.name, declaration.location,
            declaration.parameters, declaration.returnType,
            declaration.body.get(), nullptr, false, &declaration);
        const auto inherited = findMethod(declaration.name);
        ConcreteMethod current{function, declaration.name, method.isPrivate,
                               syntax.name};
        if (inherited == concrete.methods.end()) {
            concrete.methods.push_back(std::move(current));
        } else {
            const auto& base = *inherited->function;
            const auto same = [](const Parameter& a, const Parameter& b) {
                return a.type == b.type;
            };
            if (base.returnType != function->returnType ||
                !std::equal(base.parameters.begin() + 1, base.parameters.end(),
                            function->parameters.begin() + 1,
                            function->parameters.end(), same)) {
                error(*definition.source, declaration.location,
                      "Override of '" + declaration.name +
                          "' must match the inherited signature");
                continue;
            }
            *inherited = std::move(current);
        }
    }
    if (analysis_.errors.size() != before) return nullptr;
    static const Block empty;
    static const std::vector<Parameter> noParameters;
    const auto* constructor =
        syntax.constructors.empty() ? nullptr : &syntax.constructors.front();
    concrete.constructor = addFunction(
        definition, type, "constructor",
        constructor ? constructor->location : syntax.location,
        constructor ? constructor->parameters : noParameters,
        Type{TypeKind::Void}, constructor ? &constructor->body : &empty,
        constructor ? constructor->baseCall.get() : nullptr,
        concrete.parent != nullptr);
    entry = std::move(concrete);
    return &*entry;
}

bool Classes::converts(const Type& from, const Type& to) const {
    if (!from.isObject() || !to.isObject()) return false;
    auto current = from;
    while (current != to) {
        const auto found = definitions_.find(*current.customName());
        if (found == definitions_.end() || !found->second.valid ||
            current.arguments().size() !=
                found->second.syntax->parameters.size() ||
            !found->second.syntax->parent)
            return false;
        current = substitute(*found->second.syntax->parent, current);
    }
    return true;
}

void Classes::exportLayouts() {
    for (const auto& [name, concrete] : concrete_) {
        if (!concrete) continue;
        ClassLayout layout{concrete->type};
        if (concrete->parent) layout.parent = concrete->parent->type;
        for (const auto& field : concrete->fields)
            layout.fields.push_back(field.field);
        for (const auto& method : concrete->methods)
            layout.methods.push_back(method.function);
        analysis_.classes.push_back(std::move(layout));
    }
}

}  // namespace fetor::detail
