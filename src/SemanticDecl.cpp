#include "SemanticAnalyzer.hpp"
#include "Diagnostics.hpp"
#include "IntLiteral.hpp"
#include <algorithm>
#include <map>
#include <set>
#include <sstream>
#include <functional>

namespace nz {

void SemanticAnalyzer::analyzeClass(ClassDecl* cls) {
    currentClass_ = cls;
    // Register type parameters (T, K, V...) as TypeParam symbols in a scope
    symbols_.pushScope();
    for (const auto& tp : cls->typeParams) {
        Type t(TypeKind::TypeParam, tp);
        Symbol sym(SymbolKind::Class, tp, t, cls->location); // reuse Class kind or add TypeParam kind later
        symbols_.define(tp, std::move(sym));
        // also as type
        symbols_.registerType(tp, Symbol(SymbolKind::Class, tp, t, cls->location));
    }
    // Outer scope: every method (own and inherited) and inherited fields, so that
    // they can be used without `this.` and before their declaration.
    symbols_.pushScope();
    {
        ClassDecl* c = cls;
        for (int depth = 0; c && depth < 32; ++depth) {
            for (auto& m : c->members) {
                if (m->kind == DeclKind::Method || m->kind == DeclKind::Function) {
                    auto* fn = static_cast<FunctionDecl*>(m.get());
                    Symbol sym(SymbolKind::Method, fn->name, fn->returnType, fn->location);
                    sym.params = fn->params;
                    symbols_.define(fn->name, std::move(sym));
                } else if (m->kind == DeclKind::Field && c != cls) {
                    auto* f = static_cast<FieldDecl*>(m.get());
                    Symbol sym(SymbolKind::Field, f->name, f->type, f->location);
                    sym.isConst = f->isConst;
                    symbols_.define(f->name, std::move(sym));
                }
            }
            Symbol* base = c->baseClass.empty() ? nullptr : symbols_.resolveType(c->baseClass);
            c = (base && base->kind == SymbolKind::Class) ? static_cast<ClassDecl*>(base->declNode) : nullptr;
        }
    }
    symbols_.pushScope(); // class scope

    for (auto& m : cls->members)
        if (m->kind == DeclKind::Field) analyzeField(static_cast<FieldDecl*>(m.get()));
    for (auto& m : cls->members) {
        if (m->kind == DeclKind::Constructor) {
            analyzeConstructor(static_cast<ConstructorDecl*>(m.get()));
        } else if (m->kind == DeclKind::Method || m->kind == DeclKind::Function) {
            analyzeFunction(static_cast<FunctionDecl*>(m.get()), true);
        }
    }

    // Check extends
    if (!cls->baseClass.empty()) {
        Symbol* base = symbols_.resolveType(cls->baseClass);
        if (!base) {
            error(cls->location, "Base class '" + cls->baseClass + "' not found");
        } else if (base->kind != SymbolKind::Class) {
            error(cls->location, "'" + cls->baseClass + "' is not a class");
        }
    }

    // Check implements + override contracts
    checkImplements(cls);

    // Validate overrides
    for (auto& m : cls->members) {
        if (m->kind == DeclKind::Method || m->kind == DeclKind::Function) {
            auto* fn = static_cast<FunctionDecl*>(m.get());
            if (fn->isOverride) {
                checkOverride(fn, cls);
            }
        }
    }

    symbols_.popScope();
    symbols_.popScope();
    symbols_.popScope(); // type params scope
    currentClass_ = nullptr;
}

void SemanticAnalyzer::analyzeInterface(InterfaceDecl* iface) {
    symbols_.pushScope();
    for (auto& m : iface->members) {
        if (m->kind == DeclKind::Method || m->kind == DeclKind::Function) {
            auto* fn = static_cast<FunctionDecl*>(m.get());
            Symbol sym(SymbolKind::Method, fn->name, fn->returnType, fn->location);
            sym.params = fn->params;
            sym.returnType = fn->returnType;
            sym.isAbstract = true;
            sym.declNode = m.get();
            if (!symbols_.define(fn->name, sym)) {
                error(fn->location, "Duplicate method '" + fn->name + "' in interface");
            }
        }
    }
    symbols_.popScope();
}

void SemanticAnalyzer::analyzeStruct(StructDecl* strct) {
    symbols_.pushScope();
    for (auto& m : strct->members) {
        if (m->kind == DeclKind::Field) {
            analyzeField(static_cast<FieldDecl*>(m.get()));
        }
    }
    symbols_.popScope();
}

void SemanticAnalyzer::analyzeField(FieldDecl* field) {
    // Resolve field type while preserving generic type arguments (e.g. List<int>).
    if (field->type.kind == TypeKind::Class || field->type.kind == TypeKind::Unknown ||
        field->type.kind == TypeKind::Generic) {
        std::vector<Type> savedArgs = field->type.typeArgs;
        TypeKind savedKind = field->type.kind;
        Type resolved = resolveTypeName(field->type.name.empty() ? typeToString(field->type) : field->type.name);
        if (!savedArgs.empty()) {
            resolved.typeArgs = savedArgs;
            if (savedKind == TypeKind::Generic) resolved.kind = TypeKind::Generic;
        }
        field->type = resolved;
    }
    checkTypeExists(field->type, field->location);

    Symbol sym(SymbolKind::Field, field->name, field->type, field->location);
    sym.isConst = field->isConst;
    sym.isStatic = field->isStatic;
    sym.initialized = (field->initializer != nullptr);
    sym.declNode = field;

    if (!symbols_.define(field->name, sym)) {
        error(field->location, "Duplicate field '" + field->name + "'");
    }

    if (field->initializer) {
        analyzeExpr(field->initializer.get());
        Type initT = typeOf(field->initializer.get());
        if (!isAssignable(field->type, initT)) {
            error(field->initializer->kind == ExprKind::Literal ? field->initializer->location : field->location,
                  "Cannot initialize field '" + field->name +
                  "' of type " + typeToString(field->type) +
                  " with value of type " + typeToString(initT) + mismatchHint(field->type, initT));
        }
    } else {
        // Default to null / zero – mark as initialized for reference types
        // (language rule: uninitialized → null)
        sym.initialized = true;
        // We would write back, but Symbol is copied; for now the rule is noted.
    }
}

void SemanticAnalyzer::analyzeConstructor(ConstructorDecl* ctor) {
    inConstructor_ = true;
    currentFunction_ = nullptr;
    resetFunctionFacts();
    symbols_.pushScope();

    // Parameters
    for (auto& p : ctor->params) {
        Type pt = p.type;
        if (pt.kind == TypeKind::Class || pt.name.size()) {
            pt = resolveTypeName(pt.name.empty() ? typeToString(pt) : pt.name);
        }
        checkTypeExists(pt, ctor->location);
        arrDecls_[p.name]++;
        Symbol sym(SymbolKind::Parameter, p.name, pt, ctor->location);
        sym.initialized = true;
        if (!symbols_.define(p.name, sym)) {
            error(ctor->location, "Duplicate parameter '" + p.name + "'");
        }
        if (p.defaultValue) {
            analyzeExpr(p.defaultValue.get());
        }
    }

    // Register constructor itself for overload resolution (in class scope already pushed)
    Symbol ctorSym(SymbolKind::Constructor, ctor->className, Type(TypeKind::Class, ctor->className), ctor->location);
    ctorSym.params = ctor->params;
    // We allow multiple constructors with same name – overload set later

    if (ctor->body) {
        analyzeStmt(ctor->body.get());
    }

    symbols_.popScope();
    flushBoundsProbes();
    inConstructor_ = false;
}

void SemanticAnalyzer::analyzeFunction(FunctionDecl* fn, bool isMethod) {
    currentFunction_ = fn;
    inStaticContext_ = fn->isStatic;
    resetFunctionFacts();
    symbols_.pushScope();

    // Generic function parameters belong to this function only. Register them
    // before resolving the signature so T/K/V remain type parameters rather
    // than being mistaken for ordinary class names.
    for (const auto& name : fn->typeParams) {
        Type type(TypeKind::TypeParam, name);
        Symbol symbol(SymbolKind::Class, name, type, fn->location);
        if (!symbols_.define(name, symbol))
            error(fn->location, "Duplicate generic type parameter '" + name + "'");
    }

    // Resolve a declared type without discarding generic arguments or array
    // element types. The previous name-only resolution turned List<int> into
    // an unparameterized List and also erased nested types such as T[].
    std::function<Type(const Type&)> resolveDeclaredType = [&](const Type& input) -> Type {
        Type result = input;
        if (input.kind == TypeKind::Array && input.element) {
            result.element = std::make_shared<Type>(resolveDeclaredType(*input.element));
            return result;
        }
        if (input.kind == TypeKind::Generic) {
            result.typeArgs.clear();
            for (const auto& arg : input.typeArgs)
                result.typeArgs.push_back(resolveDeclaredType(arg));
            if (Symbol* declared = symbols_.resolve(input.name)) {
                // Keep the generic spelling and its arguments; only type
                // parameters need their semantic kind substituted here.
                if (declared->type.kind == TypeKind::TypeParam)
                    result.kind = TypeKind::TypeParam;
            }
            return result;
        }
        if (input.kind == TypeKind::TypeParam) return result;
        if (!input.name.empty() || input.kind == TypeKind::Class) {
            if (Symbol* local = symbols_.resolve(input.name);
                local && local->type.kind == TypeKind::TypeParam) {
                return local->type;
            }
            Type resolved = resolveTypeName(input.name.empty() ? typeToString(input) : input.name);
            if (!input.typeArgs.empty()) resolved.typeArgs = input.typeArgs;
            return resolved;
        }
        return result;
    };

    fn->returnType = resolveDeclaredType(fn->returnType);
    checkTypeExists(fn->returnType, fn->location);

    // Validate main() signature if this is the entry function
    if (fn->name == "main" && !isMethod) {
        bool retOk = (fn->returnType.kind == TypeKind::Void || fn->returnType.kind == TypeKind::Int);
        bool paramsOk = false;
        if (fn->params.empty()) {
            paramsOk = true;
        } else if (fn->params.size() == 1) {
            const Type& pt = fn->params[0].type;
            // Allow unresolved string[] (Array of String) or already resolved
            Type resolved = resolveDeclaredType(pt);
            if (resolved.kind == TypeKind::Array && resolved.element &&
                resolved.element->kind == TypeKind::String)
                paramsOk = true;
            else if (pt.kind == TypeKind::Array && pt.element &&
                     (pt.element->kind == TypeKind::String || pt.element->name == "string"))
                paramsOk = true;
        }
        if (!retOk || !paramsOk) {
            error(fn->location,
                  "main must be one of: void main(), int main(), void main(string[] args), int main(string[] args)");
        }
    }

    // Parameters
    for (auto& p : fn->params) {
        Type pt = resolveDeclaredType(p.type);
        checkTypeExists(pt, fn->location);
        p.type = pt;  // persist TypeParam (and nested) resolution into the AST for codegen
        arrDecls_[p.name]++;
        Symbol sym(SymbolKind::Parameter, p.name, pt, fn->location);
        sym.initialized = true;
        if (!symbols_.define(p.name, sym)) {
            error(fn->location, "Duplicate parameter '" + p.name + "'");
        }
        if (p.defaultValue) analyzeExpr(p.defaultValue.get());
    }

    // Register the function/method in the *outer* scope (class or global)
    // We already pushed function scope, so we define in parent if possible.
    // For simplicity define in current (function) scope is not visible outside;
    // real implementation would define before pushing. Here we just analyze body.

    if (fn->body) {
        analyzeStmt(fn->body.get());
        if (fn->returnType.kind != TypeKind::Void && fn->returnType.kind != TypeKind::Unknown &&
            !alwaysReturns(fn->body.get()))
            warn(fn->location, "Function '" + fn->name + "' returns " + typeToString(fn->returnType) +
                               " but some paths reach the end without a 'return' (the result will be null/0)");
    }

    symbols_.popScope();
    flushBoundsProbes();
    currentFunction_ = nullptr;
    inStaticContext_ = false;
}

// ------------------------------------------------------------
// Override & implements
// ------------------------------------------------------------
void SemanticAnalyzer::checkOverride(FunctionDecl* method, ClassDecl* cls) {
    if (cls->baseClass.empty() && cls->interfaces.empty()) {
        error(method->location, "'override' specified but class has no base class or interface");
        return;
    }

    auto hasMatch = [&](const std::vector<DeclPtr>& members) {
        for (auto& m : members) {
            if (m->kind != DeclKind::Method && m->kind != DeclKind::Function) continue;
            auto* bm = static_cast<FunctionDecl*>(m.get());
            // Simple arity check (full signature later)
            if (bm->name == method->name && bm->params.size() == method->params.size()) return true;
        }
        return false;
    };

    // Base class (and, transitively, its own base classes / interfaces)
    if (!cls->baseClass.empty()) {
        Symbol* baseSym = symbols_.resolveType(cls->baseClass);
        if (!baseSym || !baseSym->declNode) return;      // unknown base: reported elsewhere
        if (baseSym->kind == SymbolKind::Class) {
            auto* baseCls = static_cast<ClassDecl*>(baseSym->declNode);
            if (hasMatch(baseCls->members)) return;
        }
    }
    // Interfaces implemented by this class
    for (const auto& ifaceName : cls->interfaces) {
        Symbol* isym = symbols_.resolveType(ifaceName);
        if (isym && isym->kind == SymbolKind::Interface && isym->declNode) {
            if (hasMatch(static_cast<InterfaceDecl*>(isym->declNode)->members)) return;
        }
    }

    std::string where = cls->baseClass.empty() ? "its interfaces"
                                               : "base class '" + cls->baseClass + "' or its interfaces";
    error(method->location, "No matching method '" + method->name + "' found in " + where + " to override");
}

void SemanticAnalyzer::checkImplements(ClassDecl* cls) {
    for (const auto& ifaceName : cls->interfaces) {
        Symbol* isym = symbols_.resolveType(ifaceName);
        if (!isym) {
            error(cls->location, "Interface '" + ifaceName + "' not found");
            continue;
        }
        if (isym->kind != SymbolKind::Interface) {
            error(cls->location, "'" + ifaceName + "' is not an interface");
            continue;
        }
        auto* iface = static_cast<InterfaceDecl*>(isym->declNode);
        if (!iface) continue;

        for (auto& im : iface->members) {
            auto* req = static_cast<FunctionDecl*>(im.get());
            bool implemented = false;
            for (auto& cm : cls->members) {
                if (cm->kind != DeclKind::Method && cm->kind != DeclKind::Function) continue;
                auto* impl = static_cast<FunctionDecl*>(cm.get());
                if (impl->name == req->name && impl->params.size() == req->params.size()) {
                    implemented = true;
                    break;
                }
            }
            if (!implemented && !cls->isAbstract) {
                error(cls->location, "Class '" + cls->name +
                      "' does not implement interface method '" + req->name + "'");
            }
        }
    }
}

// ------------------------------------------------------------
// Statements
// ------------------------------------------------------------

} // namespace nz
