#include "Symbol.hpp"

namespace nz {

namespace {

bool isOverloadable(SymbolKind k) {
    return k == SymbolKind::Function || k == SymbolKind::Method || k == SymbolKind::Constructor;
}

bool sameParamList(const std::vector<Param>& a, const std::vector<Param>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (a[i].type.kind != b[i].type.kind) return false;
        if (a[i].type.name != b[i].type.name) return false;
        if (a[i].type.kind == TypeKind::Array) {
            if (!a[i].type.element || !b[i].type.element) return false;
            if (a[i].type.element->kind != b[i].type.element->kind) return false;
            if (a[i].type.element->name != b[i].type.element->name) return false;
        }
        if (a[i].type.typeArgs.size() != b[i].type.typeArgs.size()) return false;
    }
    return true;
}

} // namespace

bool Scope::define(const std::string& name, Symbol sym) {
    auto it = symbols_.find(name);
    if (it == symbols_.end()) {
        symbols_.emplace(name, std::move(sym));
        return true;
    }

    Symbol& existing = it->second;
    if (isOverloadable(existing.kind) && isOverloadable(sym.kind) && existing.kind == sym.kind) {
        if (sameParamList(existing.params, sym.params)) return false;
        for (const auto& o : existing.overloads) {
            if (sameParamList(o.params, sym.params)) return false;
        }
        existing.overloads.push_back(std::move(sym));
        return true;
    }
    return false;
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

void Scope::resolveAll(const std::string& name, std::vector<Symbol*>& out) {
    auto it = symbols_.find(name);
    if (it != symbols_.end()) {
        out.push_back(&it->second);
        for (auto& o : it->second.overloads)
            out.push_back(&o);
        return;
    }
    if (parent_) parent_->resolveAll(name, out);
}

SymbolTable::SymbolTable() : global_(nullptr), current_(&global_) {}

void SymbolTable::pushScope() {
    auto s = std::make_unique<Scope>(current_);
    current_ = s.get();
    scopes_.push_back(std::move(s));
}

void SymbolTable::popScope() {
    if (current_ == &global_) return;
    current_ = current_->parent();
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

void SymbolTable::resolveAll(const std::string& name, std::vector<Symbol*>& out) {
    current_->resolveAll(name, out);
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
