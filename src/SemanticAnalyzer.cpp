#include "SemanticAnalyzer.hpp"
#include <algorithm>
#include <sstream>

namespace nz {

SemanticAnalyzer::SemanticAnalyzer() = default;

void SemanticAnalyzer::error(const Token& loc, const std::string& msg) {
    errors_.push_back({loc, msg});
}

void SemanticAnalyzer::note(const Token& loc, const std::string& msg) {
    // For now treat notes as non-fatal errors so tests can see them
    errors_.push_back({loc, "[note] " + msg});
}

Type SemanticAnalyzer::makeBuiltin(TypeKind k) const {
    return Type(k);
}

std::string SemanticAnalyzer::typeToString(const Type& t) const {
    switch (t.kind) {
        case TypeKind::Int:     return "int";
        case TypeKind::Bool:    return "bool";
        case TypeKind::Double:  return "double";
        case TypeKind::String:  return "string";
        case TypeKind::Void:    return "void";
        case TypeKind::Null:    return "null";
        case TypeKind::Array:
            return (t.element ? typeToString(*t.element) : "?") + "[]";
        case TypeKind::Class:
        case TypeKind::Struct:
        case TypeKind::Interface:
            return t.name.empty() ? "<named>" : t.name;
        case TypeKind::Map:     return "map";
        default:                return "unknown";
    }
}

Type SemanticAnalyzer::resolveTypeName(const std::string& name) {
    if (name == "int")    return makeBuiltin(TypeKind::Int);
    if (name == "bool")   return makeBuiltin(TypeKind::Bool);
    if (name == "double") return makeBuiltin(TypeKind::Double);
    if (name == "string") return makeBuiltin(TypeKind::String);
    if (name == "void")   return makeBuiltin(TypeKind::Void);

    Symbol* s = symbols_.resolveType(name);
    if (s) {
        Type t = s->type;
        t.name = name;
        return t;
    }
    // Unknown type – still create a placeholder so analysis can continue
    Type t(TypeKind::Class, name);
    return t;
}

bool SemanticAnalyzer::typesCompatible(const Type& a, const Type& b) const {
    if (a.kind == TypeKind::Unknown || b.kind == TypeKind::Unknown) return true;
    if (a.kind == TypeKind::Null || b.kind == TypeKind::Null) return true; // null is compatible with reference types

    // Class / Struct / Interface are all "named" types: a constructor call may be typed as Class
    // while the declaration resolved to Struct or Interface, so compare by name, not by kind.
    auto isNamed = [](TypeKind k) {
        return k == TypeKind::Class || k == TypeKind::Struct || k == TypeKind::Interface;
    };
    if (isNamed(a.kind) && isNamed(b.kind)) {
        return a.name == b.name || a.name.empty() || b.name.empty();
    }

    if (a.kind != b.kind) {
        // numeric promotions (very simple)
        if ((a.kind == TypeKind::Int && b.kind == TypeKind::Double) ||
            (a.kind == TypeKind::Double && b.kind == TypeKind::Int))
            return true;
        return false;
    }

    if (a.kind == TypeKind::Array) {
        if (!a.element || !b.element) return true;
        return typesCompatible(*a.element, *b.element);
    }

    if (a.kind == TypeKind::Class || a.kind == TypeKind::Struct || a.kind == TypeKind::Interface) {
        return a.name == b.name || a.name.empty() || b.name.empty();
    }
    return true;
}

// true if class/interface `sub` is `super`, extends it, or implements it (transitively).
static bool isSubtypeName(SymbolTable& syms, const std::string& sub, const std::string& super, int depth = 0) {
    if (sub == super) return true;
    if (depth > 32) return false;                       // guard against cyclic hierarchies
    Symbol* sym = syms.resolveType(sub);
    if (!sym || sym->kind != SymbolKind::Class || !sym->declNode) return false;
    auto* cls = static_cast<ClassDecl*>(sym->declNode);
    for (const auto& i : cls->interfaces)
        if (isSubtypeName(syms, i, super, depth + 1)) return true;
    return !cls->baseClass.empty() && isSubtypeName(syms, cls->baseClass, super, depth + 1);
}

bool SemanticAnalyzer::isAssignable(const Type& target, const Type& value) const {
    auto isNamed = [](TypeKind k) {
        return k == TypeKind::Class || k == TypeKind::Struct || k == TypeKind::Interface;
    };
    // Shape s = Rect(...)  /  Animal a = Dog(...)  : upcast to base class or interface
    if (isNamed(target.kind) && isNamed(value.kind) && !target.name.empty() && !value.name.empty() &&
        target.name != value.name) {
        return isSubtypeName(const_cast<SymbolTable&>(symbols_), value.name, target.name);
    }
    return typesCompatible(target, value);
}

// ------------------------------------------------------------
// Entry points
// ------------------------------------------------------------
bool SemanticAnalyzer::analyze(CompilationUnit& unit) {
    errors_.clear();
    analyzingFiles_.insert(unit.filename.empty() ? "<main>" : unit.filename);

    // Built-in functions
    {
        Symbol readLineSym(SymbolKind::Function, "readLine", Type(TypeKind::String), Token{});
        readLineSym.returnType = Type(TypeKind::String);
        symbols_.define("readLine", std::move(readLineSym));

        Symbol writeSym(SymbolKind::Function, "write", Type(TypeKind::Void), Token{});
        writeSym.returnType = Type(TypeKind::Void);
        symbols_.define("write", std::move(writeSym));

        Symbol pi(SymbolKind::Function, "parseInt", Type(TypeKind::Int), Token{});
        pi.returnType = Type(TypeKind::Int);
        symbols_.define("parseInt", std::move(pi));

        Symbol pd(SymbolKind::Function, "parseDouble", Type(TypeKind::Double), Token{});
        pd.returnType = Type(TypeKind::Double);
        symbols_.define("parseDouble", std::move(pd));

        const std::pair<const char*, TypeKind> natives[] = {
            {"toString", TypeKind::String}, {"nzFileWrite", TypeKind::Void},
            {"nzFileRead", TypeKind::String}, {"nzFileExists", TypeKind::Bool},
            {"nzNow", TypeKind::Unknown},
            {"nzFileWriteBytes", TypeKind::Void}, {"nzFileSize", TypeKind::Int},
            {"nzCharCode", TypeKind::Int}, {"nzFromCharCode", TypeKind::String}};
        for (auto& [name, kind] : natives) {
            Symbol fs(SymbolKind::Function, name, Type(kind), Token{});
            fs.returnType = Type(kind);
            symbols_.define(name, std::move(fs));
        }
        {   // nzFileReadBytes(path) -> int[]
            Type arr(TypeKind::Array);
            arr.element = std::make_shared<Type>(TypeKind::Int);
            Symbol fs(SymbolKind::Function, "nzFileReadBytes", arr, Token{});
            fs.returnType = arr;
            symbols_.define("nzFileReadBytes", std::move(fs));
        }
    }

    // Pass 1: register all types
    collectTypes(unit);

    // Built-in classes (unless the program declares its own)
    for (const char* n : {"Thread", "Lock"})
        if (!symbols_.resolveType(n))
            symbols_.registerType(n, Symbol(SymbolKind::Class, n, Type(TypeKind::Class, n), Token{}));

    // Pass 2: analyze declarations
    for (auto& d : unit.declarations) {
        analyzeDecl(d.get());
    }

    analyzingFiles_.erase(unit.filename.empty() ? "<main>" : unit.filename);
    return !hasErrors();
}

bool SemanticAnalyzer::analyzeProject(std::vector<std::unique_ptr<CompilationUnit>>& units) {
    errors_.clear();
    for (auto& u : units) {
        loadedUnits_[u->filename] = u.get();
    }
    for (auto& u : units) {
        if (!analyze(*u)) {
            // continue collecting all errors
        }
    }
    return !hasErrors();
}

// ------------------------------------------------------------
// Collect types (classes, interfaces, structs)
// ------------------------------------------------------------
void SemanticAnalyzer::collectTypes(CompilationUnit& unit) {
    for (auto& d : unit.declarations) {
        // Top-level functions are visible everywhere (also from earlier code and
        // from files that import them).
        if (d->kind == DeclKind::Function) {
            auto* fn = static_cast<FunctionDecl*>(d.get());
            if (!symbols_.resolve(fn->name)) {
                Symbol fs(SymbolKind::Function, fn->name, fn->returnType, fn->location);
                fs.returnType = fn->returnType;
                fs.declNode = d.get();
                symbols_.define(fn->name, std::move(fs));
            }
            continue;
        }
        if (d->kind == DeclKind::Global) {
            auto* v = static_cast<GlobalDecl*>(d.get())->var.get();
            Symbol gs(SymbolKind::Variable, v->name, v->type, v->location);
            gs.isConst = v->isConst;
            gs.initialized = true;
            if (!symbols_.define(v->name, std::move(gs)))
                error(v->location, "Redeclaration of '" + v->name + "'");
            continue;
        }
        if (d->kind == DeclKind::Class) {
            auto* cls = static_cast<ClassDecl*>(d.get());
            if (symbols_.resolveType(cls->name)) {
                error(cls->location, "Duplicate type name '" + cls->name + "'");
            }
            Symbol sym(SymbolKind::Class, cls->name, Type(TypeKind::Class, cls->name), cls->location);
            sym.declNode = d.get();
            sym.isAbstract = cls->isAbstract;
            symbols_.registerType(cls->name, std::move(sym));
        } else if (d->kind == DeclKind::Interface) {
            auto* iface = static_cast<InterfaceDecl*>(d.get());
            Symbol sym(SymbolKind::Interface, iface->name, Type(TypeKind::Interface, iface->name), iface->location);
            sym.declNode = d.get();
            symbols_.registerType(iface->name, std::move(sym));
        } else if (d->kind == DeclKind::Struct) {
            auto* s = static_cast<StructDecl*>(d.get());
            Symbol sym(SymbolKind::Struct, s->name, Type(TypeKind::Struct, s->name), s->location);
            sym.declNode = d.get();
            symbols_.registerType(s->name, std::move(sym));
        }
    }
}

void SemanticAnalyzer::analyzeDecl(Decl* decl) {
    if (!decl) return;
    switch (decl->kind) {
        case DeclKind::Import: {
            auto* imp = static_cast<ImportDecl*>(decl);
            // Multi-file loading is performed by the driver (UnitLoader).
            note(imp->location, "Import \"" + imp->path + "\" recorded");
            break;
        }
        case DeclKind::Package: {
            // package nz.math; – recorded for future package-name checks
            break;
        }
        case DeclKind::Global: {
            auto* v = static_cast<GlobalDecl*>(decl)->var.get();
            if (!v->type.name.empty()) v->type = resolveTypeName(v->type.name);
            if (v->initializer) {
                analyzeExpr(v->initializer.get());
                Type it = typeOf(v->initializer.get());
                if (v->type.kind == TypeKind::Unknown && it.kind != TypeKind::Array) v->type = it;
                if (!isAssignable(v->type, it))
                    error(v->location, "Type mismatch: cannot assign " + typeToString(it) +
                          " to variable of type " + typeToString(v->type));
            }
            if (Symbol* s = symbols_.resolve(v->name)) s->type = v->type;
            break;
        }
        case DeclKind::Class:
            analyzeClass(static_cast<ClassDecl*>(decl));
            break;
        case DeclKind::Interface:
            analyzeInterface(static_cast<InterfaceDecl*>(decl));
            break;
        case DeclKind::Struct:
            analyzeStruct(static_cast<StructDecl*>(decl));
            break;
        case DeclKind::Function:
            analyzeFunction(static_cast<FunctionDecl*>(decl), false);
            break;
        default:
            break;
    }
}

void SemanticAnalyzer::analyzeClass(ClassDecl* cls) {
    currentClass_ = cls;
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
    // Resolve field type
    if (field->type.kind == TypeKind::Class || field->type.kind == TypeKind::Unknown) {
        field->type = resolveTypeName(field->type.name.empty() ? typeToString(field->type) : field->type.name);
    }
    if (field->type.kind == TypeKind::Array && field->type.element) {
        // already ok
    }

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
            error(field->location, "Cannot initialize field '" + field->name +
                  "' of type " + typeToString(field->type) +
                  " with value of type " + typeToString(initT));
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
    symbols_.pushScope();

    // Parameters
    for (auto& p : ctor->params) {
        Type pt = p.type;
        if (pt.kind == TypeKind::Class || pt.name.size()) {
            pt = resolveTypeName(pt.name.empty() ? typeToString(pt) : pt.name);
        }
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
    inConstructor_ = false;
}

void SemanticAnalyzer::analyzeFunction(FunctionDecl* fn, bool isMethod) {
    currentFunction_ = fn;
    inStaticContext_ = fn->isStatic;

    // Resolve return type
    if (fn->returnType.kind == TypeKind::Class || !fn->returnType.name.empty()) {
        fn->returnType = resolveTypeName(fn->returnType.name.empty() ?
                                         typeToString(fn->returnType) : fn->returnType.name);
    }

    symbols_.pushScope();

    // Parameters
    for (auto& p : fn->params) {
        Type pt = p.type;
        if (!pt.name.empty() || pt.kind == TypeKind::Class) {
            pt = resolveTypeName(pt.name.empty() ? typeToString(pt) : pt.name);
        }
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
    } else if (!fn->isOverride && isMethod && currentClass_ && !currentClass_->isAbstract) {
        // Non-abstract class with method without body → error unless interface style
        // (we already allow signature-only for abstract)
    }

    symbols_.popScope();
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
void SemanticAnalyzer::analyzeStmt(Stmt* stmt) {
    if (!stmt) return;

    switch (stmt->kind) {
        case StmtKind::Block: {
            auto* b = static_cast<BlockStmt*>(stmt);
            symbols_.pushScope();
            for (auto& s : b->statements) analyzeStmt(s.get());
            symbols_.popScope();
            break;
        }
        case StmtKind::VarDecl: {
            auto* v = static_cast<VarDeclStmt*>(stmt);
            // Resolve type
            if (!v->type.name.empty() || v->type.kind == TypeKind::Class) {
                v->type = resolveTypeName(v->type.name.empty() ? typeToString(v->type) : v->type.name);
            }
            if (v->type.kind == TypeKind::Array && v->type.element &&
                !v->type.element->name.empty()) {
                *v->type.element = resolveTypeName(v->type.element->name);
            }

            if (v->type.kind == TypeKind::Unknown && v->initializer) {   // const x = expr;
                Type inferred = typeOf(v->initializer.get());
                if (inferred.kind != TypeKind::Array) v->type = inferred;
            }
            Symbol sym(SymbolKind::Variable, v->name, v->type, v->location);
            sym.isConst = v->isConst;
            sym.initialized = (v->initializer != nullptr) || true; // language default → null
            if (!symbols_.define(v->name, sym)) {
                error(v->location, "Redeclaration of '" + v->name + "' in the same scope");
            }

            if (v->initializer) {
                analyzeExpr(v->initializer.get());
                Type it = typeOf(v->initializer.get());
                if (!isAssignable(v->type, it)) {
                    error(v->location, "Type mismatch: cannot assign " + typeToString(it) +
                          " to variable of type " + typeToString(v->type));
                }
            }
            break;
        }
        case StmtKind::Expr: {
            auto* e = static_cast<ExprStmt*>(stmt);
            analyzeExpr(e->expr.get());
            break;
        }
        case StmtKind::If: {
            auto* i = static_cast<IfStmt*>(stmt);
            analyzeExpr(i->condition.get());
            Type ct = typeOf(i->condition.get());
            if (ct.kind != TypeKind::Bool && ct.kind != TypeKind::Unknown) {
                error(i->location, "Condition of 'if' must be bool, got " + typeToString(ct));
            }
            analyzeStmt(i->thenBranch.get());
            if (i->elseBranch) analyzeStmt(i->elseBranch.get());
            break;
        }
        case StmtKind::While: {
            auto* w = static_cast<WhileStmt*>(stmt);
            analyzeExpr(w->condition.get());
            ++loopDepth_;
            analyzeStmt(w->body.get());
            --loopDepth_;
            break;
        }
        case StmtKind::DoWhile: {
            auto* d = static_cast<DoWhileStmt*>(stmt);
            ++loopDepth_;
            analyzeStmt(d->body.get());
            --loopDepth_;
            analyzeExpr(d->condition.get());
            break;
        }
        case StmtKind::For: {
            auto* f = static_cast<ForStmt*>(stmt);
            symbols_.pushScope();
            if (f->init) analyzeStmt(f->init.get());
            if (f->condition) analyzeExpr(f->condition.get());
            if (f->increment) analyzeExpr(f->increment.get());
            ++loopDepth_;
            analyzeStmt(f->body.get());
            --loopDepth_;
            symbols_.popScope();
            break;
        }
        case StmtKind::Return: {
            auto* r = static_cast<ReturnStmt*>(stmt);
            if (r->value) {
                analyzeExpr(r->value.get());
                if (currentFunction_ && currentFunction_->returnType.kind != TypeKind::Void) {
                    Type rt = typeOf(r->value.get());
                    if (!isAssignable(currentFunction_->returnType, rt)) {
                        error(r->location, "Return type mismatch: expected " +
                              typeToString(currentFunction_->returnType) +
                              ", got " + typeToString(rt));
                    }
                }
            } else if (currentFunction_ && currentFunction_->returnType.kind != TypeKind::Void) {
                error(r->location, "Non-void function must return a value");
            }
            break;
        }
        case StmtKind::Break: {
            if (loopDepth_ <= 0 && switchDepth_ <= 0) {
                error(stmt->location, "'break' used outside of a loop or switch");
            }
            break;
        }
        case StmtKind::Continue: {
            if (loopDepth_ <= 0) {
                error(stmt->location, "'continue' used outside of a loop");
            }
            break;
        }
        case StmtKind::Try: {
            auto* t = static_cast<TryStmt*>(stmt);
            analyzeStmt(t->body.get());
            symbols_.pushScope();
            if (t->catchType.kind == TypeKind::Unknown ||
                (t->catchType.kind == TypeKind::Class && t->catchType.name.empty())) {
                t->catchType = makeBuiltin(TypeKind::String);
            }
            Symbol catchSym(SymbolKind::Variable, t->catchName, t->catchType, t->location);
            catchSym.initialized = true;
            if (!symbols_.define(t->catchName, catchSym)) {
                error(t->location, "Redeclaration of catch variable '" + t->catchName + "'");
            }
            analyzeStmt(t->catchBody.get());
            symbols_.popScope();
            break;
        }
        case StmtKind::Throw: {
            auto* th = static_cast<ThrowStmt*>(stmt);
            if (th->value) analyzeExpr(th->value.get());
            else error(stmt->location, "'throw' requires an expression");
            break;
        }
        case StmtKind::Switch: {
            auto* s = static_cast<SwitchStmt*>(stmt);
            analyzeExpr(s->condition.get());
            ++switchDepth_;
            for (auto& c : s->cases) {
                if (c.value) analyzeExpr(c.value.get());
                for (auto& st : c.body) analyzeStmt(st.get());
            }
            --switchDepth_;
            break;
        }
        default:
            break;
    }
}

// ------------------------------------------------------------
// Expressions
// ------------------------------------------------------------
void SemanticAnalyzer::analyzeExpr(Expr* expr) {
    if (!expr) return;

    switch (expr->kind) {
        case ExprKind::Literal:
            // already typed
            break;
        case ExprKind::Ident: {
            auto* id = static_cast<IdentExpr*>(expr);
            Symbol* s = symbols_.resolve(id->name);
            if (!s) {
                // Type name as static receiver (String.valueOf, Int.parseInt, …)
                // or unresolved
                static const char* builtinStatic[] = {
                    "String", "string", "Int", "Integer", "int", "Double", "double", "Math", "Base", nullptr
                };
                bool builtin = false;
                for (int i = 0; builtinStatic[i]; ++i) {
                    if (id->name == builtinStatic[i]) { builtin = true; break; }
                }
                if (!builtin && !symbols_.resolveType(id->name)) {
                    error(id->location, "Undefined identifier '" + id->name + "'");
                }
            } else {
                ensureInitialized(s, id->location);
            }
            break;
        }
        case ExprKind::This: {
            checkThisUsage(expr->location);
            break;
        }
        case ExprKind::Unary: {
            auto* u = static_cast<UnaryExpr*>(expr);
            analyzeExpr(u->operand.get());
            if (u->op == TokenType::PlusPlus || u->op == TokenType::MinusMinus)
                checkConstAssignment(u->operand.get(), u->location);
            break;
        }
        case ExprKind::Binary: {
            auto* b = static_cast<BinaryExpr*>(expr);
            analyzeExpr(b->left.get());
            analyzeExpr(b->right.get());
            // Simple type check for arithmetic
            Type lt = typeOf(b->left.get());
            Type rt = typeOf(b->right.get());
            if (b->op == TokenType::Plus || b->op == TokenType::Minus ||
                b->op == TokenType::Star || b->op == TokenType::Slash ||
                b->op == TokenType::Percent) {
                if (!typesCompatible(lt, rt) && lt.kind != TypeKind::String) {
                    // allow string + anything for concatenation later
                    if (lt.kind != TypeKind::Unknown && rt.kind != TypeKind::Unknown) {
                        // soft warning
                    }
                }
            }
            break;
        }
        case ExprKind::Assign: {
            auto* a = static_cast<AssignExpr*>(expr);
            analyzeExpr(a->target.get());
            analyzeExpr(a->value.get());
            checkConstAssignment(a->target.get(), a->location);

            Type tt = typeOf(a->target.get());
            Type vt = typeOf(a->value.get());
            if (!isAssignable(tt, vt)) {
                error(a->location, "Cannot assign " + typeToString(vt) +
                      " to " + typeToString(tt));
            }
            break;
        }
        case ExprKind::Call: {
            auto* c = static_cast<CallExpr*>(expr);
            analyzeExpr(c->callee.get());
            for (auto& arg : c->args) analyzeExpr(arg.get());

            // Very basic: if callee is Ident, try to find function
            if (c->callee->kind == ExprKind::Ident) {
                auto* id = static_cast<IdentExpr*>(c->callee.get());
                Symbol* s = symbols_.resolve(id->name);
                if (s && (s->kind == SymbolKind::Function || s->kind == SymbolKind::Method)) {
                    // arity check (simplified)
                    if (s->params.size() != c->args.size()) {
                        // allow default params later
                    }
                }
            }
            break;
        }
        case ExprKind::Member: {
            auto* m = static_cast<MemberExpr*>(expr);
            analyzeExpr(m->object.get());
            if (m->member == "valueOf" && m->object->kind == ExprKind::Ident) {
                const std::string& n = static_cast<IdentExpr*>(m->object.get())->name;
                if (n == "String" || n == "string")
                    error(m->location, "String.valueOf(x) was removed: use toString(x)");
            }
            if (m->object->kind == ExprKind::Ident &&
                static_cast<IdentExpr*>(m->object.get())->name == "Base" && !symbols_.resolveType("Base") &&
                !symbols_.resolve("Base") && m->member != "Bin" && m->member != "Oct" &&
                m->member != "Dec" && m->member != "Hex") {
                error(m->location, "Unknown base 'Base." + m->member + "' (use Bin, Oct, Dec or Hex)");
            }
            // Member existence checked later when we have full class info
            break;
        }
        case ExprKind::Index: {
            auto* i = static_cast<IndexExpr*>(expr);
            analyzeExpr(i->object.get());
            analyzeExpr(i->index.get());
            Type ot = typeOf(i->object.get());
            if (ot.kind != TypeKind::Array && ot.kind != TypeKind::Map &&
                ot.kind != TypeKind::Unknown && ot.kind != TypeKind::String) {
                error(i->location, "Cannot index type " + typeToString(ot));
            }
            break;
        }
        case ExprKind::Construct: {
            auto* n = static_cast<ConstructExpr*>(expr);
            Symbol* t = symbols_.resolveType(n->typeName);
            if (!t) {
                error(n->location, "Unknown type '" + n->typeName + "' in constructor call");
            } else if (t->kind != SymbolKind::Class && t->kind != SymbolKind::Struct) {
                error(n->location, "'" + n->typeName + "' is not a constructible type");
            }
            for (auto& a : n->args) analyzeExpr(a.get());
            // Overload resolution would go here (arity + types)
            break;
        }
        case ExprKind::Ternary: {
            auto* t = static_cast<TernaryExpr*>(expr);
            analyzeExpr(t->cond.get());
            analyzeExpr(t->thenExpr.get());
            analyzeExpr(t->elseExpr.get());
            break;
        }
        case ExprKind::ArrayLiteral: {
            auto* a = static_cast<ArrayLiteralExpr*>(expr);
            for (auto& e : a->elements) analyzeExpr(e.get());
            break;
        }
        case ExprKind::MapLiteral: {
            auto* m = static_cast<MapLiteralExpr*>(expr);
            for (auto& [k, v] : m->entries) {
                analyzeExpr(k.get());
                analyzeExpr(v.get());
            }
            break;
        }
        default:
            break;
    }
}

Type SemanticAnalyzer::typeOf(const Expr* expr) {
    if (!expr) return makeBuiltin(TypeKind::Unknown);

    switch (expr->kind) {
        case ExprKind::Literal: {
            auto* l = static_cast<const LiteralExpr*>(expr);
            switch (l->litKind) {
                case LiteralExpr::LitKind::Int: {
                    // Audit fix: out-of-range integer literals used to wrap silently
                    // (99999999999 -> 1215752191). Decimal literals must fit in int32;
                    // hex/binary/octal literals may use the full 32-bit pattern.
                    const std::string& v = l->value;
                    int base = 10;
                    std::string digits = v;
                    if (v.size() >= 3 && ((v[0] == '0' && (v[1] == 'x' || v[1] == 'X')))) { base = 16; digits = v.substr(2); }
                    else if (v.size() >= 3 && (v[0] == 'B' || v[0] == 'b') && (v[1] == 'x' || v[1] == 'X')) { base = 2; digits = v.substr(2); }
                    else if (v.size() >= 3 && (v[0] == 'C' || v[0] == 'c') && (v[1] == 'x' || v[1] == 'X')) { base = 8; digits = v.substr(2); }
                    unsigned long long limit = (base == 10) ? 2147483647ULL : 4294967295ULL;
                    bool tooBig = false;
                    try {
                        size_t used = 0;
                        unsigned long long n = std::stoull(digits, &used, base);
                        tooBig = (used != digits.size()) || n > limit;
                    } catch (...) { tooBig = true; }
                    if (tooBig) error(l->location, "Integer literal '" + v + "' is out of range for int (max " +
                                      (base == 10 ? "2147483647" : "0xFFFFFFFF") + ")");
                    return makeBuiltin(TypeKind::Int);
                }
                case LiteralExpr::LitKind::Double: return makeBuiltin(TypeKind::Double);
                case LiteralExpr::LitKind::Bool:   return makeBuiltin(TypeKind::Bool);
                case LiteralExpr::LitKind::String: return makeBuiltin(TypeKind::String);
                case LiteralExpr::LitKind::Null:   return makeBuiltin(TypeKind::Null);
            }
            break;
        }
        case ExprKind::Ident: {
            auto* id = static_cast<const IdentExpr*>(expr);
            Symbol* s = symbols_.resolve(id->name);
            if (s) return s->type;
            Symbol* t = symbols_.resolveType(id->name);
            if (t) return t->type;
            return makeBuiltin(TypeKind::Unknown);
        }
        case ExprKind::This: {
            if (currentClass_) return Type(TypeKind::Class, currentClass_->name);
            return makeBuiltin(TypeKind::Unknown);
        }
        case ExprKind::Binary: {
            auto* b = static_cast<const BinaryExpr*>(expr);
            Type lt = typeOf(b->left.get());
            // comparisons → bool
            if (b->op == TokenType::EqEq || b->op == TokenType::NotEq ||
                b->op == TokenType::Lt || b->op == TokenType::Le ||
                b->op == TokenType::Gt || b->op == TokenType::Ge ||
                b->op == TokenType::AndAnd || b->op == TokenType::OrOr) {
                return makeBuiltin(TypeKind::Bool);
            }
            return lt; // simplistic
        }
        case ExprKind::Unary: {
            auto* u = static_cast<const UnaryExpr*>(expr);
            if (u->op == TokenType::Not) return makeBuiltin(TypeKind::Bool);
            return typeOf(u->operand.get());
        }
        case ExprKind::Assign:
            return typeOf(static_cast<const AssignExpr*>(expr)->value.get());
        case ExprKind::Call:
            // unknown until we have return type of callee
            return makeBuiltin(TypeKind::Unknown);
        case ExprKind::Member:
            return makeBuiltin(TypeKind::Unknown);
        case ExprKind::Index: {
            auto* i = static_cast<const IndexExpr*>(expr);
            Type ot = typeOf(i->object.get());
            if (ot.kind == TypeKind::Array && ot.element) return *ot.element;
            return makeBuiltin(TypeKind::Unknown);
        }
        case ExprKind::Construct: {
            auto* n = static_cast<const ConstructExpr*>(expr);
            return Type(TypeKind::Class, n->typeName);
        }
        case ExprKind::Ternary: {
            auto* t = static_cast<const TernaryExpr*>(expr);
            return typeOf(t->thenExpr.get()); // approximate
        }
        case ExprKind::ArrayLiteral: {
            Type t(TypeKind::Array);
            t.element = std::make_shared<Type>(TypeKind::Unknown);
            return t;
        }
        case ExprKind::MapLiteral:
            return Type(TypeKind::Map);
        default:
            break;
    }
    return makeBuiltin(TypeKind::Unknown);
}

void SemanticAnalyzer::checkThisUsage(const Token& loc) {
    if (!currentClass_) {
        error(loc, "'this' can only be used inside a class method or constructor");
        return;
    }
    if (inStaticContext_) {
        error(loc, "'this' cannot be used in a static context");
    }
}

void SemanticAnalyzer::checkConstAssignment(const Expr* target, const Token& loc) {
    if (!target) return;
    if (target->kind == ExprKind::Ident) {
        auto* id = static_cast<const IdentExpr*>(target);
        Symbol* s = symbols_.resolve(id->name);
        if (s && s->isConst) {
            error(loc, "Cannot assign to const variable '" + id->name + "'");
        }
    }
    if (target->kind == ExprKind::Member) {          // FileMode.Write = ...
        auto* m = static_cast<const MemberExpr*>(target);
        if (m->object->kind != ExprKind::Ident) return;
        Symbol* t = symbols_.resolveType(static_cast<const IdentExpr*>(m->object.get())->name);
        if (!t || t->kind != SymbolKind::Class || !t->declNode) return;
        for (auto& d : static_cast<ClassDecl*>(t->declNode)->members) {
            if (d->kind != DeclKind::Field) continue;
            auto* f = static_cast<FieldDecl*>(d.get());
            if (f->name == m->member && f->isConst) error(loc, "Cannot assign to const field '" + f->name + "'");
        }
    }
}

void SemanticAnalyzer::ensureInitialized(Symbol* sym, const Token& loc) {
    if (!sym) return;
    // Language rule: uninitialized → null, so we treat them as initialized
    // with the default. No hard error for now.
    (void)loc;
}

Symbol* SemanticAnalyzer::resolveOverload(const std::string& /*name*/,
                                          const std::vector<ExprPtr>& /*args*/,
                                          const std::vector<Symbol*>& candidates) {
    // Placeholder – return first match for now
    if (!candidates.empty()) return candidates[0];
    return nullptr;
}

} // namespace nz
