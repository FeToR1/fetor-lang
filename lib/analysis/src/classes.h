#pragma once

#include <map>
#include <set>

#include "fetor/cfg.h"

namespace fetor::detail {

struct MemberBody {
    // The source and body belong to the input AST. AnalysisResult owns the
    // concrete signature and any synthesized base call.
    const std::string* source;
    const Function* signature;
    const Block* body;
    const Expression* baseCall;
    Type owner;
};

struct ConcreteField {
    Field field;
    std::string owner;
};
struct ConcreteMethod {
    const Function* function;
    std::string name;
    bool isPrivate;
    std::string owner;
};
struct ConcreteClass {
    Type type;
    const ConcreteClass* parent = nullptr;
    std::vector<ConcreteField> fields;
    std::vector<ConcreteMethod> methods;
    const Function* constructor = nullptr;
};

class Classes {
   public:
    explicit Classes(AnalysisResult& analysis);
    std::optional<Type> resolveTypeRef(const Type& type, const Type& owner,
                                       const std::string& source,
                                       SourceLocation location);
    bool validate(const Type& type, const std::string& source,
                  SourceLocation location, const Class* scope = nullptr);
    const ConcreteClass* resolve(const Type& type, const std::string& source,
                                 SourceLocation location);
    bool converts(const Type& from, const Type& to) const;
    const std::vector<MemberBody>& bodies() const { return bodies_; }
    void exportLayouts();

   private:
    struct Definition {
        const Class* syntax;
        const std::string* source;
        bool valid = true;
    };
    AnalysisResult& analysis_;
    std::map<std::string, Definition> definitions_;
    std::map<Type, std::optional<ConcreteClass>> concrete_;
    std::set<std::string> symbols_;
    std::vector<MemberBody> bodies_;
    std::size_t nextSymbol_ = 0;

    void checkDefinition(Definition& definition);
    Type substitute(const Type& type, const Type& owner) const;
    const Function* addFunction(const Definition& definition, const Type& type,
                                std::string name, SourceLocation location,
                                const std::vector<Parameter>& parameters,
                                const Type& result, const Block* body,
                                const Expression* baseCall,
                                bool hasParent = false,
                                const Function* declaration = nullptr);
    void error(const std::string& source, SourceLocation location,
               std::string message);
};

}  // namespace fetor::detail
