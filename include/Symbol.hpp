#pragma once
#include "AST.hpp"
#include <string>
#include <unordered_map>
#include <vector>
#include <memory>
#include <optional>

namespace nz {

enum class SymbolKind {
    Variable,
    Parameter,
    Field,
    Function,
    Method,
    Constructor,
    Class,
    Interface,
    Struct,
    Enum,
    TypeAlias
};

struct Symbol {
    SymbolKind kind;
    std::string name;
    Type type;
    bool isConst = false;
    bool isStatic = false;
    bool isOverride = false;
    bool initialized = false;       // for definite assignment / default-to-null

    // For functions / methods / constructors
    std::vector<Param> params;      // copy of parameters (for overload resolution)
    Type returnType;
    bool isAbstract = false;        // interface / abstract method

    // Visibility of a class member (Field / Method) and the class that declares it
    AccessLevel access = AccessLevel::Public;
    std::string ownerClass;         // empty for locals, globals and built-ins

    // Source location for diagnostics
    Token location;

    // Link back to AST node (optional)
    Decl* declNode = nullptr;

    Symbol() = default;
    Symbol(SymbolKind k, std::string n, Type t, Token loc)
        : kind(k), name(std::move(n)), type(std::move(t)), location(std::move(loc)) {}
};

// Nested scope
class Scope {
public:
    explicit Scope(Scope* parent = nullptr) : parent_(parent) {}

    // Returns false if already defined in *this* scope (shadowing outer is allowed)
    bool define(const std::string& name, Symbol sym);

    // Lookup from current scope outward
    Symbol* resolve(const std::string& name);
    const Symbol* resolve(const std::string& name) const;

    Scope* parent() const { return parent_; }

    // All symbols defined in this scope (for debugging / dumps)
    const std::unordered_map<std::string, Symbol>& symbols() const { return symbols_; }

private:
    Scope* parent_ = nullptr;
    std::unordered_map<std::string, Symbol> symbols_;
};

// Global symbol table manager
class SymbolTable {
public:
    SymbolTable();

    void pushScope();
    void popScope();

    Scope* current() { return current_; }
    const Scope* current() const { return current_; }
    Scope* global() { return &global_; }

    bool define(const std::string& name, Symbol sym);
    Symbol* resolve(const std::string& name);
    const Symbol* resolve(const std::string& name) const;

    // Class / interface registry (global)
    void registerType(const std::string& name, Symbol sym);
    Symbol* resolveType(const std::string& name);

private:
    Scope global_;
    Scope* current_;
    std::vector<std::unique_ptr<Scope>> scopes_;   // ownership of nested scopes
    std::unordered_map<std::string, Symbol> types_; // classes, interfaces, structs
};

} // namespace nz
