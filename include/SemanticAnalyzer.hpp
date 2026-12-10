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

struct SemanticError {
    Token location;
    std::string message;

    std::string toString() const {
        return "Semantic error at " + std::to_string(location.line) + ":" +
               std::to_string(location.column) + " : " + message;
    }
};

class SemanticAnalyzer {
public:
    SemanticAnalyzer();

    // Analyze a single compilation unit (or multiple for imports)
    bool analyze(CompilationUnit& unit);

    // Multi-file support (simple)
    bool analyzeProject(std::vector<std::unique_ptr<CompilationUnit>>& units);

    const std::vector<SemanticError>& errors() const { return errors_; }
    bool hasErrors() const { return !errors_.empty(); }

    // For tests / debugging
    SymbolTable& symbols() { return symbols_; }

private:
    SymbolTable symbols_;
    std::vector<SemanticError> errors_;

    // Current context
    ClassDecl* currentClass_ = nullptr;
    FunctionDecl* currentFunction_ = nullptr;
    bool inStaticContext_ = false;
    bool inConstructor_ = false;
    int loopDepth_ = 0;
    int switchDepth_ = 0;

    // Import tracking (circular detection)
    std::unordered_set<std::string> analyzingFiles_;
    std::unordered_map<std::string, CompilationUnit*> loadedUnits_;

    // Helpers
    void error(const Token& loc, const std::string& msg);
    void note(const Token& loc, const std::string& msg); // non-fatal for now

    // Type utilities
    bool typesCompatible(const Type& a, const Type& b) const;
    bool isAssignable(const Type& target, const Type& value) const;
    Type typeOf(const Expr* expr);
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

    // Default initialization
    void ensureInitialized(Symbol* sym, const Token& loc);
};

} // namespace nz
