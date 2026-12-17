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
    bool initialized = false;

    std::vector<Param> params;
    Type returnType;
    bool isAbstract = false;

    AccessLevel access = AccessLevel::Public;
    std::string ownerClass;

    Token location;
    Decl* declNode = nullptr;

    // Additional overloads with the same name (different parameter lists)
    std::vector<Symbol> overloads;

    Symbol() = default;
    Symbol(SymbolKind k, std::string n, Type t, Token loc)
        : kind(k), name(std::move(n)), type(std::move(t)), location(std::move(loc)) {}
};

class Scope {
public:
    explicit Scope(Scope* parent = nullptr) : parent_(parent) {}

    bool define(const std::string& name, Symbol sym);
    Symbol* resolve(const std::string& name);
    const Symbol* resolve(const std::string& name) const;
    void resolveAll(const std::string& name, std::vector<Symbol*>& out);

    Scope* parent() const { return parent_; }
    const std::unordered_map<std::string, Symbol>& symbols() const { return symbols_; }

private:
    Scope* parent_ = nullptr;
    std::unordered_map<std::string, Symbol> symbols_;
};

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
    void resolveAll(const std::string& name, std::vector<Symbol*>& out);

    void registerType(const std::string& name, Symbol sym);
    Symbol* resolveType(const std::string& name);

private:
    Scope global_;
    Scope* current_;
    std::vector<std::unique_ptr<Scope>> scopes_;
    std::unordered_map<std::string, Symbol> types_;
};

} // namespace nz
