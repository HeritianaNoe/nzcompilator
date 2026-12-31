#pragma once
#include "AST.hpp"
#include "Symbol.hpp"
#include <vector>
#include <string>
#include <unordered_set>
#include <set>
#include <unordered_map>
#include <memory>
#include <iostream>

namespace nz {

// Shared helpers used across Semantic* translation units
size_t editDistance(const std::string& a, const std::string& b);
std::string closest(const std::string& name, const std::vector<std::string>& candidates);


struct SemanticError {
    Token location;
    std::string message;

    std::string toString() const {
        return "Semantic error at " + std::to_string(location.line) + ":" +
               std::to_string(location.column) + " : " + message;
    }

    // "file:line:col: error: message" + source line and caret (see Diagnostics.hpp)
    std::string format(const char* severity = "error") const;
};

class SemanticAnalyzer {
public:
    SemanticAnalyzer();

    // Analyze a single compilation unit (or multiple for imports)
    bool analyze(CompilationUnit& unit);

    // Multi-file support (simple)
    bool analyzeProject(std::vector<std::unique_ptr<CompilationUnit>>& units);

    const std::vector<SemanticError>& errors() const { return errors_; }
    // Non-fatal diagnostics (unreachable code, constant division by zero, constant index out of
    // bounds, missing return...). They never make analyze() fail.
    const std::vector<SemanticError>& warnings() const { return warnings_; }
    bool hasErrors() const { return !errors_.empty(); }

    // For tests / debugging
    SymbolTable& symbols() { return symbols_; }

private:
    SymbolTable symbols_;
    std::vector<SemanticError> errors_;
    std::vector<SemanticError> warnings_;
    std::unordered_set<std::string> diagKeys_;      // de-duplication of identical diagnostics

    // Constant-index bounds check (per function): see flushBoundsProbes()
    struct BoundsProbe { std::string name; long long index; long long length; Token loc; };
    std::vector<BoundsProbe> probes_;
    std::unordered_map<std::string, int> arrDecls_;
    std::unordered_map<std::string, long long> arrLen_;
    std::unordered_set<std::string> arrMutated_;
    void resetFunctionFacts();
    void flushBoundsProbes();
    void markMutated(const Expr* e);

    // Current context
    ClassDecl* currentClass_ = nullptr;
    FunctionDecl* currentFunction_ = nullptr;
    bool inStaticContext_ = false;
    bool inConstructor_ = false;
    bool systemImported_ = true;        // `import nz.system;` seen (Thread / Lock / Future / ThreadPool)
    static bool isSystemType(const std::string& n) {
        return n == "Thread" || n == "Lock" || n == "Future" || n == "ThreadPool";
    }
    std::string systemHint(const std::string& n) const {
        if (n == "List" || n == "Map" || n == "Set" || n == "Queue" || n == "Stack")
            return " (" + n + " is part of the package nz.collections: add 'import nz.collections;' at the top of the file)";
        return (!systemImported_ && isSystemType(n))
            ? " (" + n + " is part of the package nz.system: add 'import nz.system;' at the top of the file)" : "";
    }
    void checkFutureConstruct(ConstructExpr* n);
    const Expr* calleeNode_ = nullptr;    // callee of the call being analysed
    bool calleeContext_ = false;        // analysing the callee of a call: "Undefined function"
    int loopDepth_ = 0;
    int switchDepth_ = 0;

    // Import tracking (circular detection)
    std::unordered_set<std::string> analyzingFiles_;
    std::unordered_map<std::string, CompilationUnit*> loadedUnits_;

    // Helpers
    void error(const Token& loc, const std::string& msg);
    void warn(const Token& loc, const std::string& msg);
    void note(const Token& loc, const std::string& msg); // non-fatal for now

    // Type utilities
    bool typesCompatible(const Type& a, const Type& b) const;
    bool isAssignable(const Type& target, const Type& value) const;
    Type typeOf(const Expr* expr);
    Type inferGenericCallType(const FunctionDecl* fn, const CallExpr* call);   // identity(42) -> int
    std::string typeToString(const Type& t) const;
    Type makeBuiltin(TypeKind k) const;
    Type resolveTypeName(const std::string& name);

    // Passes
    void collectTypes(CompilationUnit& unit);          // first pass: register classes/interfaces/structs
    void analyzeDecl(Decl* decl);
    void analyzeClass(ClassDecl* cls);
    void analyzeInterface(InterfaceDecl* iface);
    void analyzeStruct(StructDecl* strct);
    void analyzeEnum(EnumDecl* en);
    void analyzeFunction(FunctionDecl* fn, bool isMethod = false);
    void analyzeConstructor(ConstructorDecl* ctor);
    void analyzeField(FieldDecl* field);

    void analyzeStmt(Stmt* stmt);
    void analyzeExpr(Expr* expr);
    void checkFilterLambda(LambdaExpr* fn, const Type& elem);                      // type-checks and may annotate later
    Type checkMapLambda(LambdaExpr* fn, const Type& elem);                         // returns the mapped element type

    // Specific checks
    void checkOverride(FunctionDecl* method, ClassDecl* cls);
    void checkMissingOverride(FunctionDecl* method, ClassDecl* cls);
    void checkInheritedContract(FunctionDecl* method, ClassDecl* cls);   // return type vs inherited method
    void checkImplements(ClassDecl* cls);

    // Inherited methods of a class: every method of its base-class chain and every method of the
    // interfaces implemented along that chain (Java-like member lookup).
    struct InheritedMethod {
        FunctionDecl* fn = nullptr;
        std::string owner;                  // declaring class / interface
        bool fromInterface = false;
        bool abstract = false;              // must be implemented by a concrete class
        std::vector<std::string> typeParams;   // type parameters in scope for fn (wildcards)
    };
    void collectInherited(ClassDecl* cls, std::vector<InheritedMethod>& out);
    // Methods of interface `name` and of all its parent interfaces (extends), each once.
    void collectIfaceMethods(const std::string& name, std::vector<InheritedMethod>& out,
                             std::set<std::string>& seen, int depth = 0);
    // true if class/interface `sub` is `super`, extends it or implements it (transitively)
    bool derivesFrom(const std::string& sub, const std::string& super) const;
    // Java-like visibility: may the code being analysed use a member declared in `owner`?
    bool canAccess(AccessLevel level, const std::string& owner) const;
    void checkMemberAccess(const Token& loc, const std::string& member, AccessLevel level, const std::string& owner);
    bool sameParams(const std::vector<Param>& a, const std::vector<std::string>& tpA,
                    const std::vector<Param>& b, const std::vector<std::string>& tpB) const;
    bool sameSigType(const Type& a, const std::vector<std::string>& tpA,
                     const Type& b, const std::vector<std::string>& tpB) const;
    std::string methodSig(const FunctionDecl* fn) const;
    // `Base(...)` statements of constructors: they chain to the parent constructor, they do not
    // instantiate the (possibly abstract) base class.
    std::unordered_set<const Expr*> superCalls_;
    static bool isMapType(const Type& t) { return t.name == "Map" && t.typeArgs.size() == 2; }
    void lowerMapLiteral(const Type& declared, ExprPtr& init);
    void checkThisUsage(const Token& loc);
    void checkConstAssignment(const Expr* target, const Token& loc);
    Symbol* resolveOverload(const std::string& name, const std::vector<ExprPtr>& args,
                            const std::vector<Symbol*>& candidates);

    // Diagnostics helpers
    static bool isIntType(const Type& t) { return t.kind == TypeKind::Int; }
    static bool isNumeric(const Type& t) {
        return t.kind == TypeKind::Int || t.kind == TypeKind::Double;
    }
    static bool isKnownPrimitive(const Type& t) {
        return t.kind == TypeKind::Int || t.kind == TypeKind::Double ||
               t.kind == TypeKind::Bool || t.kind == TypeKind::String;
    }
    std::string mismatchHint(const Type& target, const Type& value) const;
    void checkTypeExists(const Type& t, const Token& loc);
    void checkCondition(Expr* cond, const char* what, const Token& loc);
    std::string suggestName(const std::string& name);
    bool alwaysReturns(const Stmt* s) const;
    void checkArguments(const std::string& what, const std::vector<Param>& params,
                        const std::vector<ExprPtr>& args, const Token& loc);
    std::string signatureOf(const std::string& name, const std::vector<Param>& params) const;

    struct MemberInfo {
        bool found = false;
        bool unknown = false;          // hierarchy not fully known: do not report anything
        Type type;                     // field type (or method return type)
        std::vector<FunctionDecl*> methods;
        AccessLevel access = AccessLevel::Public;   // of the member that was found
        std::string owner;                           // class that declares it ("" = no visibility rule)
        std::vector<std::string> allNames;   // for "did you mean"
    };
    void lookupMember(const std::string& typeName, const std::string& member, MemberInfo& out, int depth = 0);

    // Default initialization
    void ensureInitialized(Symbol* sym, const Token& loc);
};

} // namespace nz
