#include "SemanticAnalyzer.hpp"
#include "Diagnostics.hpp"
#include "IntLiteral.hpp"
#include <algorithm>
#include <map>
#include <set>
#include <unordered_set>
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
                    sym.returnType = fn->returnType;
                    sym.access = fn->access;
                    sym.ownerClass = c->name;
                    sym.declNode = fn;
                    symbols_.define(fn->name, std::move(sym));
                } else if (m->kind == DeclKind::Field && c != cls) {
                    auto* f = static_cast<FieldDecl*>(m.get());
                    Symbol sym(SymbolKind::Field, f->name, f->type, f->location);
                    sym.isConst = f->isConst;
                    sym.access = f->access;
                    sym.ownerClass = c->name;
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
            if (fn->isOverride && !fn->body && cls->isAbstract) {
                error(fn->location, "'override' is not allowed on abstract method '" + fn->name +
                      "' (it has no body)");
            } else if (fn->isOverride) {
                checkOverride(fn, cls);
            } else {
                checkMissingOverride(fn, cls);
            }
            checkInheritedContract(fn, cls);
        }
    }

    symbols_.popScope();
    symbols_.popScope();
    symbols_.popScope(); // type params scope
    currentClass_ = nullptr;
}

void SemanticAnalyzer::collectIfaceMethods(const std::string& name, std::vector<InheritedMethod>& out,
                                           std::set<std::string>& seen, int depth) {
    if (depth > 32 || !seen.insert(name).second) return;          // diamond / cycle: visit once
    Symbol* isym = symbols_.resolveType(name);
    if (!isym || isym->kind != SymbolKind::Interface || !isym->declNode) return;
    auto* iface = static_cast<InterfaceDecl*>(isym->declNode);
    for (auto& m : iface->members) {
        if (m->kind != DeclKind::Method && m->kind != DeclKind::Function) continue;
        auto* fn = static_cast<FunctionDecl*>(m.get());
        InheritedMethod im;
        im.fn = fn; im.owner = iface->name; im.fromInterface = true; im.abstract = true;
        im.typeParams = iface->typeParams;
        im.typeParams.insert(im.typeParams.end(), fn->typeParams.begin(), fn->typeParams.end());
        out.push_back(std::move(im));
    }
    for (const auto& p : iface->parents) collectIfaceMethods(p, out, seen, depth + 1);
}

// Future<T>(function, args...) : runs `function(args...)` on a new thread, get() returns its result.
void SemanticAnalyzer::checkFutureConstruct(ConstructExpr* n) {
    if (n->typeArgs.size() != 1) {
        error(n->location, "Future needs exactly one type argument: Future<int>(function, args...)");
        return;
    }
    if (n->args.empty() || n->args[0]->kind != ExprKind::Ident) {
        error(n->location, "Future<T>(...) expects the name of a top-level function as first argument");
        return;
    }
    const std::string& fname = static_cast<IdentExpr*>(n->args[0].get())->name;
    Symbol* fs = symbols_.resolve(fname);
    if (!fs || fs->kind != SymbolKind::Function || !fs->declNode || fs->declNode->kind != DeclKind::Function) {
        error(n->args[0]->location, "'" + fname + "' is not a top-level function (Future<T>(function, args...))");
        return;
    }
    auto* fn = static_cast<FunctionDecl*>(fs->declNode);
    const Type& want = n->typeArgs[0];
    if (fn->returnType.kind == TypeKind::Void) {
        error(n->args[0]->location, "Function '" + fname + "' returns nothing: a Future<T> needs a function that returns a value (use Thread for void functions)");
    } else if (!isAssignable(want, fn->returnType)) {
        error(n->args[0]->location, "Function '" + fname + "' returns " + typeToString(fn->returnType) +
              " but the Future is declared as Future<" + typeToString(want) + ">");
    }
    if (n->args.size() - 1 > fn->params.size())
        error(n->location, "Too many arguments for '" + fname + "': it takes " + std::to_string(fn->params.size()));
    else {
        for (size_t i = n->args.size() - 1; i < fn->params.size(); ++i)
            if (!fn->params[i].defaultValue) {
                error(n->location, "Missing argument " + std::to_string(i + 1) + " ('" + fn->params[i].name + "') for '" + fname + "'");
                break;
            }
    }
}

void SemanticAnalyzer::analyzeInterface(InterfaceDecl* iface) {
    // interface B extends A, C : parents must be interfaces, without cycles
    bool parentsOk = true;
    for (const auto& pname : iface->parents) {
        Symbol* ps = symbols_.resolveType(pname);
        if (!ps) { error(iface->location, "Interface '" + pname + "' not found"); parentsOk = false; }
        else if (ps->kind != SymbolKind::Interface) { error(iface->location, "'" + pname + "' is not an interface"); parentsOk = false; }
    }
    if (parentsOk && !iface->parents.empty()) {
        std::set<std::string> visiting;
        bool cyclic = false;
        std::function<void(const std::string&, int)> walk = [&](const std::string& n, int depth) {
            if (cyclic || depth > 64) return;
            if (n == iface->name && depth > 0) { cyclic = true; return; }
            if (!visiting.insert(n).second) return;
            Symbol* s = symbols_.resolveType(n);
            if (!s || s->kind != SymbolKind::Interface || !s->declNode) return;
            for (const auto& p : static_cast<InterfaceDecl*>(s->declNode)->parents) walk(p, depth + 1);
        };
        walk(iface->name, 0);
        if (cyclic) {
            error(iface->location, "Cyclic interface inheritance: '" + iface->name + "' extends itself through its parents");
            parentsOk = false;
        }
    }
    if (parentsOk) {
        // a method that repeats a parent's signature must keep its return type
        std::vector<InheritedMethod> up;
        std::set<std::string> seen;
        seen.insert(iface->name);
        for (const auto& p : iface->parents) collectIfaceMethods(p, up, seen);
        for (auto& m : iface->members) {
            if (m->kind != DeclKind::Method && m->kind != DeclKind::Function) continue;
            auto* fn = static_cast<FunctionDecl*>(m.get());
            std::vector<std::string> tpM = iface->typeParams;
            tpM.insert(tpM.end(), fn->typeParams.begin(), fn->typeParams.end());
            for (const auto& im : up) {
                if (im.fn->name != fn->name || !sameParams(fn->params, tpM, im.fn->params, im.typeParams)) continue;
                if (sameSigType(fn->returnType, tpM, im.fn->returnType, im.typeParams)) break;
                error(fn->location, "Method '" + signatureOf(fn->name, fn->params) + "' returns " +
                      typeToString(fn->returnType) + " but interface " + im.owner + " declares it as " +
                      typeToString(im.fn->returnType) + " (a redeclared method must keep the return type)");
                break;
            }
        }
    }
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
        } else {
            // A struct is plain data: fields only (no methods, no constructors).
            std::string what = m->kind == DeclKind::Constructor ? "a constructor" : "methods";
            error(m->location, "struct '" + strct->name + "' cannot have " + what +
                               ": a struct holds fields only; declare a class if you need behaviour");
        }
    }
    symbols_.popScope();
}

void SemanticAnalyzer::analyzeEnum(EnumDecl* en) {
    // Variants are compile-time constants of the enum type (underlying int = index).
    // Accessed as EnumName.Variant via MemberExpr analysis.
    std::unordered_set<std::string> seen;
    for (const auto& v : en->variants) {
        if (!seen.insert(v).second) {
            error(en->location, "Duplicate enum variant '" + v + "' in enum '" + en->name + "'");
        }
    }
    if (en->variants.empty()) {
        error(en->location, "Enum '" + en->name + "' has no variants");
    }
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
    // Piece[] / Piece[][]: an enum element must be typed as an enum (int), not as a class (pointer)
    for (Type* t = &field->type; t->kind == TypeKind::Array && t->element; t = t->element.get()) {
        Symbol* es = symbols_.resolveType(t->element->name);
        if (es && es->kind == SymbolKind::Enum) t->element->kind = TypeKind::Enum;
    }
    checkTypeExists(field->type, field->location);

    Symbol sym(SymbolKind::Field, field->name, field->type, field->location);
    sym.isConst = field->isConst;
    sym.isStatic = field->isStatic;
    sym.initialized = (field->initializer != nullptr);
    sym.declNode = field;
    if (currentClass_) { sym.access = field->access; sym.ownerClass = currentClass_->name; }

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
        // Default value: 0 / 0.0 / false / "" (objects and arrays: null) – always initialized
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

    // `Base(...)` statements chain to the parent constructor: they are not instantiations.
    if (ctor->body && currentClass_ && !currentClass_->baseClass.empty() && ctor->body->kind == StmtKind::Block) {
        for (auto& st : static_cast<BlockStmt*>(ctor->body.get())->statements) {
            if (!st || st->kind != StmtKind::Expr) continue;
            auto* e = static_cast<ExprStmt*>(st.get())->expr.get();
            if (e && e->kind == ExprKind::Construct &&
                static_cast<ConstructExpr*>(e)->typeName == currentClass_->baseClass)
                superCalls_.insert(e);
        }
    }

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
            error(fn->location, "Function '" + fn->name + "' returns " + typeToString(fn->returnType) +
                               " but some paths reach the end without a 'return' or 'throw'");
    }

    symbols_.popScope();
    flushBoundsProbes();
    currentFunction_ = nullptr;
    inStaticContext_ = false;
}

// ------------------------------------------------------------
// Override & implements
// ------------------------------------------------------------
// Type identity used to compare method signatures. Type parameters (T, K, V...) of either side are
// wildcards: `Comparable<T>` and `Foo implements Comparable<Foo>` must stay compatible.
bool SemanticAnalyzer::sameSigType(const Type& a, const std::vector<std::string>& tpA,
                                   const Type& b, const std::vector<std::string>& tpB) const {
    auto wild = [](const Type& t, const std::vector<std::string>& tp) {
        if (t.kind == TypeKind::Unknown || t.kind == TypeKind::TypeParam) return true;
        return !t.name.empty() && std::find(tp.begin(), tp.end(), t.name) != tp.end();
    };
    if (wild(a, tpA) || wild(b, tpB)) return true;
    auto named = [](TypeKind k) {
        return k == TypeKind::Class || k == TypeKind::Struct || k == TypeKind::Interface || k == TypeKind::Generic;
    };
    if (named(a.kind) && named(b.kind)) {
        if (!a.name.empty() && !b.name.empty() && a.name != b.name) return false;
        if (!a.typeArgs.empty() && a.typeArgs.size() == b.typeArgs.size())
            for (size_t i = 0; i < a.typeArgs.size(); ++i)
                if (!sameSigType(a.typeArgs[i], tpA, b.typeArgs[i], tpB)) return false;
        return true;
    }
    if (a.kind != b.kind) return false;
    if (a.kind == TypeKind::Array) {
        if (!a.element || !b.element) return true;
        return sameSigType(*a.element, tpA, *b.element, tpB);
    }
    return true;
}

bool SemanticAnalyzer::sameParams(const std::vector<Param>& a, const std::vector<std::string>& tpA,
                                  const std::vector<Param>& b, const std::vector<std::string>& tpB) const {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (!sameSigType(a[i].type, tpA, b[i].type, tpB)) return false;
    return true;
}

std::string SemanticAnalyzer::methodSig(const FunctionDecl* fn) const {
    return typeToString(fn->returnType) + " " + signatureOf(fn->name, fn->params);
}

void SemanticAnalyzer::collectInherited(ClassDecl* cls, std::vector<InheritedMethod>& out) {
    std::set<const ClassDecl*> seen;
    std::function<void(ClassDecl*, int)> walk = [&](ClassDecl* c, int depth) {
        if (!c || depth > 32 || !seen.insert(c).second) return;
        // interfaces implemented by this class (a class used as base also contributes its own)
        // (an interface also brings the methods of the interfaces it extends)
        std::set<std::string> seenIfaces;
        for (const auto& ifaceName : c->interfaces) collectIfaceMethods(ifaceName, out, seenIfaces);
        if (c->baseClass.empty()) return;
        Symbol* bsym = symbols_.resolveType(c->baseClass);
        if (!bsym || bsym->kind != SymbolKind::Class || !bsym->declNode) return;
        auto* base = static_cast<ClassDecl*>(bsym->declNode);
        for (auto& m : base->members) {
            if (m->kind != DeclKind::Method && m->kind != DeclKind::Function) continue;
            auto* fn = static_cast<FunctionDecl*>(m.get());
            if (fn->isStatic) continue;
            InheritedMethod im;
            im.fn = fn; im.owner = base->name; im.fromInterface = false;
            // a body-less method is abstract only inside an abstract class (native/extern stubs are not)
            im.abstract = !fn->body && base->isAbstract;
            im.typeParams = base->typeParams;
            im.typeParams.insert(im.typeParams.end(), fn->typeParams.begin(), fn->typeParams.end());
            out.push_back(std::move(im));
        }
        walk(base, depth + 1);
    };
    walk(cls, 0);
}

// ------------------------------------------------------------
// Override & implements (Java rules: same name + same parameter types, covariant return type)
// ------------------------------------------------------------
void SemanticAnalyzer::checkOverride(FunctionDecl* method, ClassDecl* cls) {
    if (cls->baseClass.empty() && cls->interfaces.empty()) {
        error(method->location, "'override' specified but class has no base class or interface");
        return;
    }

    // Unknown base / interface: reported elsewhere, do not pile up errors.
    if (!cls->baseClass.empty()) {
        Symbol* b = symbols_.resolveType(cls->baseClass);
        if (!b || !b->declNode) return;
    }

    std::vector<InheritedMethod> inh;
    collectInherited(cls, inh);

    std::vector<const InheritedMethod*> sameName;
    for (const auto& im : inh)
        if (im.fn->name == method->name && !im.fn->isStatic) sameName.push_back(&im);

    std::vector<std::string> tpM = cls->typeParams;
    tpM.insert(tpM.end(), method->typeParams.begin(), method->typeParams.end());
    // 'override' is reserved for replacing a method that has a body. Implementing an interface
    // method or an abstract method is written without it. collectInherited() lists the nearest
    // base class first, so the first class match tells whether there is a body to override.
    const InheritedMethod* contract = nullptr;
    for (const auto* im : sameName) {
        if (!sameParams(method->params, tpM, im->fn->params, im->typeParams)) continue;
        if (im->fromInterface) { if (!contract) contract = im; continue; }
        if (!im->abstract) return;   // overrides a concrete method
        contract = im;
        break;
    }
    if (contract) {
        const std::string what = contract->fromInterface ? "interface method '" : "abstract method '";
        error(method->location, "'override' is not allowed on '" + signatureOf(method->name, method->params) +
              "': it implements " + what + contract->owner + "." + methodSig(contract->fn) +
              "'. Remove 'override' (it is only for methods that have a body)");
        return;
    }

    std::string where = cls->baseClass.empty() ? "its interfaces"
                                               : "base class '" + cls->baseClass + "' or its interfaces";
    if (sameName.empty()) {
        error(method->location, "No matching method '" + method->name + "' found in " + where + " to override");
        return;
    }
    // Same name exists but with other parameters: in Java this is an overload, not an override.
    std::string found;
    for (const auto* im : sameName)
        found += (found.empty() ? "" : ", ") + im->owner + "." + methodSig(im->fn);
    error(method->location, "Method '" + signatureOf(method->name, method->params) +
          "' does not override any method of " + where + ": parameter types differ from " + found);
}

// Replacing a base class method that has a body must be written with 'override'.
void SemanticAnalyzer::checkMissingOverride(FunctionDecl* method, ClassDecl* cls) {
    if (method->isStatic || !method->body || cls->baseClass.empty()) return;
    std::vector<InheritedMethod> inh;
    collectInherited(cls, inh);
    std::vector<std::string> tpM = cls->typeParams;
    tpM.insert(tpM.end(), method->typeParams.begin(), method->typeParams.end());
    for (const auto& im : inh) {
        if (im.fromInterface || im.fn->name != method->name) continue;
        if (!sameParams(method->params, tpM, im.fn->params, im.typeParams)) continue;
        // the nearest base class declaration decides
        if (im.abstract || im.fn->access == AccessLevel::Private) return;
        error(method->location, "Missing 'override' on '" + signatureOf(method->name, method->params) +
              "': it replaces " + im.owner + "." + methodSig(im.fn) + ". Write 'override' before the return type");
        return;
    }
}

// A method that has the same name and parameter types as an inherited one must return a compatible
// type (identical, or a subclass for reference types), with or without `override`.
void SemanticAnalyzer::checkInheritedContract(FunctionDecl* method, ClassDecl* cls) {
    if (method->isStatic) return;
    std::vector<InheritedMethod> inh;
    collectInherited(cls, inh);
    std::vector<std::string> tpM = cls->typeParams;
    tpM.insert(tpM.end(), method->typeParams.begin(), method->typeParams.end());
    for (const auto& im : inh) {
        if (im.fn->name != method->name || im.fn->isStatic) continue;
        if (!sameParams(method->params, tpM, im.fn->params, im.typeParams)) continue;
        const Type& got = method->returnType;
        const Type& want = im.fn->returnType;
        if (sameSigType(got, tpM, want, im.typeParams)) continue;
        auto refType = [](TypeKind k) { return k == TypeKind::Class || k == TypeKind::Struct || k == TypeKind::Interface; };
        if (refType(got.kind) && refType(want.kind) && !got.name.empty() && !want.name.empty() &&
            isAssignable(want, got)) continue;                 // covariant return type
        error(method->location, "Method '" + signatureOf(method->name, method->params) + "' returns " +
              typeToString(got) + " but " + std::string(im.fromInterface ? "interface " : "class ") + im.owner +
              " declares it as " + typeToString(want) + " (an overriding method must keep the return type)");
        return;
    }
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
    }
    // An abstract class may leave methods unimplemented; a concrete one may not.
    if (cls->isAbstract) return;

    std::vector<InheritedMethod> inh;
    collectInherited(cls, inh);

    std::set<std::string> reported;
    for (const auto& req : inh) {
        if (!req.abstract) continue;
        bool implemented = false;
        // own methods (including a body-less one: that case is a separate problem) ...
        for (auto& cm : cls->members) {
            if (cm->kind != DeclKind::Method && cm->kind != DeclKind::Function) continue;
            auto* impl = static_cast<FunctionDecl*>(cm.get());
            if (impl->isStatic || impl->name != req.fn->name) continue;
            std::vector<std::string> tp = cls->typeParams;
            tp.insert(tp.end(), impl->typeParams.begin(), impl->typeParams.end());
            if (sameParams(impl->params, tp, req.fn->params, req.typeParams)) { implemented = true; break; }
        }
        // ... or a concrete method inherited from a base class
        if (!implemented) {
            for (const auto& other : inh) {
                if (other.fromInterface || other.abstract || !other.fn->body) continue;
                if (other.fn->name != req.fn->name) continue;
                if (sameParams(other.fn->params, other.typeParams, req.fn->params, req.typeParams)) { implemented = true; break; }
            }
        }
        if (implemented) continue;

        const std::string sig = methodSig(req.fn);
        if (!reported.insert(signatureOf(req.fn->name, req.fn->params)).second) continue;
        std::string hint;
        for (auto& cm : cls->members) {
            if (cm->kind != DeclKind::Method && cm->kind != DeclKind::Function) continue;
            auto* impl = static_cast<FunctionDecl*>(cm.get());
            if (impl->name == req.fn->name && !impl->isStatic) {
                hint = " (found '" + signatureOf(impl->name, impl->params) + "': parameter types differ)";
                break;
            }
        }
        if (req.fromInterface)
            error(cls->location, "Class '" + cls->name + "' does not implement interface method '" + sig +
                  "' required by interface '" + req.owner + "'" + hint);
        else
            error(cls->location, "Class '" + cls->name + "' must implement abstract method '" + sig +
                  "' inherited from '" + req.owner + "' (or be declared abstract)" + hint);
    }
}

// ------------------------------------------------------------
// Statements
// ------------------------------------------------------------

} // namespace nz
