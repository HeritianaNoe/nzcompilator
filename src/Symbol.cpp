#include "Symbol.hpp"

namespace nz {

bool Scope::define(const std::string& name, Symbol sym) {
    if (symbols_.count(name)) return false; // already in this scope
    symbols_.emplace(name, std::move(sym));
    return true;
}

Symbol* Scope::resolve(const std::string& name) {
    auto it = symbols_.find(name);
    if (it != symbols_.end()) return &it->second;
    if (parent_) return parent_->resolve(name);
    return nullptr;
}

const Symbol* Scope::resolve(const std::string& name) const {
    auto it = symbols_.find(name);
    if (it != symbols_.end()) return &it->second;
    if (parent_) return parent_->resolve(name);
    return nullptr;
}

SymbolTable::SymbolTable() : global_(nullptr), current_(&global_) {}

void SymbolTable::pushScope() {
    auto s = std::make_unique<Scope>(current_);
    current_ = s.get();
    scopes_.push_back(std::move(s));
}

void SymbolTable::popScope() {
    if (current_ == &global_) return; // never pop global
    current_ = current_->parent();
    // unique_ptrs keep ownership; we just move the pointer
}

bool SymbolTable::define(const std::string& name, Symbol sym) {
    return current_->define(name, std::move(sym));
}

Symbol* SymbolTable::resolve(const std::string& name) {
    return current_->resolve(name);
}

const Symbol* SymbolTable::resolve(const std::string& name) const {
    return current_->resolve(name);
}

void SymbolTable::registerType(const std::string& name, Symbol sym) {
    types_[name] = std::move(sym);
}

Symbol* SymbolTable::resolveType(const std::string& name) {
    auto it = types_.find(name);
    if (it != types_.end()) return &it->second;
    return nullptr;
}

} // namespace nz
