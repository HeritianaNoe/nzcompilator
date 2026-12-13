#pragma once
#include "AST.hpp"
#include "Symbol.hpp"
#include <vector>
#include <string>
#include <unordered_set>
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
    void analyzeFunction(FunctionDecl* fn, bool isMethod = false);
    void analyzeConstructor(ConstructorDecl* ctor);
    void analyzeField(FieldDecl* field);

    void analyzeStmt(Stmt* stmt);
    void analyzeExpr(Expr* expr);                      // type-checks and may annotate later

    // Specific checks
    void checkOverride(FunctionDecl* method, ClassDecl* cls);
    void checkImplements(ClassDecl* cls);
    void checkThisUsage(const Token& loc);
    void checkConstAssignment(const Expr* target, const Token& loc);
    Symbol* resolveOverload(const std::string& name, const std::vector<ExprPtr>& args,
                            const std::vector<Symbol*>& candidates);

    // Diagnostics helpers
    static bool isNumeric(const Type& t) { return t.kind == TypeKind::Int || t.kind == TypeKind::Double; }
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
        std::vector<std::string> allNames;   // for "did you mean"
    };
    void lookupMember(const std::string& typeName, const std::string& member, MemberInfo& out, int depth = 0);

    // Default initialization
    void ensureInitialized(Symbol* sym, const Token& loc);
};

} // namespace nz
