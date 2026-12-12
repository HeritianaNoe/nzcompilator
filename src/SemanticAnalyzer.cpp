#include "SemanticAnalyzer.hpp"
#include <map>
#include "Diagnostics.hpp"
#include "IntLiteral.hpp"
#include <algorithm>
#include <functional>
#include <sstream>

namespace nz {

SemanticAnalyzer::SemanticAnalyzer() = default;

std::string SemanticError::format(const char* severity) const {
    return Diagnostics::format(location, severity, message);
}

static std::string diagKey(const char* kind, const Token& t, const std::string& msg) {
    return std::string(kind) + std::to_string(t.file) + ":" + std::to_string(t.line) + ":" +
           std::to_string(t.column) + ":" + msg;
}

void SemanticAnalyzer::error(const Token& loc, const std::string& msg) {
    // typeOf() can be evaluated several times for the same expression: report each problem once
    if (!diagKeys_.insert(diagKey("E", loc, msg)).second) return;
    errors_.push_back({loc, msg});
}

void SemanticAnalyzer::warn(const Token& loc, const std::string& msg) {
    if (!diagKeys_.insert(diagKey("W", loc, msg)).second) return;
    warnings_.push_back({loc, msg});
}

static size_t editDistance(const std::string& a, const std::string& b) {
    std::vector<size_t> prev(b.size() + 1), cur(b.size() + 1);
    for (size_t j = 0; j <= b.size(); ++j) prev[j] = j;
    for (size_t i = 1; i <= a.size(); ++i) {
        cur[0] = i;
        for (size_t j = 1; j <= b.size(); ++j) {
            size_t sub = prev[j - 1] + (std::tolower(static_cast<unsigned char>(a[i - 1])) !=
                                        std::tolower(static_cast<unsigned char>(b[j - 1])));
            cur[j] = std::min({prev[j] + 1, cur[j - 1] + 1, sub});
        }
        std::swap(prev, cur);
    }
    return prev[b.size()];
}

// Closest candidate (typo detection): "cuont" -> "count". Empty when nothing is close enough.
static std::string closest(const std::string& name, const std::vector<std::string>& candidates) {
    std::string best;
    size_t bestD = std::max<size_t>(1, name.size() / 3) + 1;
    for (const auto& c : candidates) {
        if (c == name || c.rfind("__", 0) == 0) continue;
        size_t d = editDistance(name, c);
        if (d < bestD) { bestD = d; best = c; }
    }
    return best;
}

std::string SemanticAnalyzer::suggestName(const std::string& name) {
    std::vector<std::string> names;
    for (Scope* sc = symbols_.current(); sc; sc = sc->parent())
        for (const auto& kv : sc->symbols()) names.push_back(kv.first);
    return closest(name, names);
}

std::string SemanticAnalyzer::signatureOf(const std::string& name, const std::vector<Param>& params) const {
    std::string s = name + "(";
    for (size_t i = 0; i < params.size(); ++i) {
        if (i) s += ", ";
        s += typeToString(params[i].type) + " " + params[i].name;
        if (params[i].defaultValue) s += " = ...";
    }
    return s + ")";
}

std::string SemanticAnalyzer::mismatchHint(const Type& target, const Type& value) const {
    if (target.kind == TypeKind::Int && value.kind == TypeKind::Double)
        return " (a double would lose its decimals: declare the variable as double)";
    if ((target.kind == TypeKind::Int || target.kind == TypeKind::Double) && value.kind == TypeKind::String)
        return " (a string is not a number: use parseInt(...) or parseDouble(...) to convert it)";
    if (target.kind == TypeKind::String && (value.kind == TypeKind::Int || value.kind == TypeKind::Double ||
                                            value.kind == TypeKind::Bool))
        return " (use toString(x) to convert a value to a string)";
    if (target.kind == TypeKind::Bool && (value.kind == TypeKind::Int || value.kind == TypeKind::Double))
        return " (a number is not a bool: use a comparison such as x != 0)";
    if ((target.kind == TypeKind::Int || target.kind == TypeKind::Double) && value.kind == TypeKind::Bool)
        return " (a bool is not a number)";
    if (target.kind == TypeKind::Array && value.kind != TypeKind::Array && value.kind != TypeKind::Unknown)
        return " (arrays are written with brackets: [1, 2, 3])";
    return "";
}

// A known-but-undeclared type name: `String`, `boolean`, `Foo`... with the right spelling when we can guess it.
void SemanticAnalyzer::checkTypeExists(const Type& t, const Token& loc) {
    const Type* b = &t;
    while (b->kind == TypeKind::Array && b->element) b = b->element.get();
    // Type parameters are valid inside generic scopes
    if (b->kind == TypeKind::TypeParam) return;
    if (b->kind == TypeKind::Generic) {
        // Base name must exist; check each type argument
        if (!b->name.empty() && !symbols_.resolveType(b->name)) {
            error(loc, "Unknown generic type '" + b->name + "' (is the class declared, or is its 'import' missing?)");
        }
        for (const auto& arg : b->typeArgs) checkTypeExists(arg, loc);
        return;
    }
    if (b->kind != TypeKind::Class || b->name.empty() || symbols_.resolveType(b->name)) return;
    const std::string& n = b->name;
    std::string hint;
    if (n == "String" || n == "str" || n == "char" || n == "Char" || n == "Character") hint = " (the string type is 'string', in lowercase)";
    else if (n == "boolean" || n == "Boolean" || n == "Bool") hint = " (the boolean type is 'bool')";
    else if (n == "Int" || n == "Integer" || n == "long" || n == "Long" || n == "short" || n == "byte") hint = " (the integer type is 'int')";
    else if (n == "float" || n == "Float" || n == "Double" || n == "Number" || n == "num") hint = " (the decimal type is 'double')";
    else if (n == "object" || n == "Object" || n == "any" || n == "Any")
        hint = " (there is no universal type: declare an interface or a base class)";
    else if (n == "List" || n == "ArrayList" || n == "Array")
        hint = " (use List<T> from nz.collections, or arrays Type[] e.g. int[] values)";
    else hint = " (is the class declared, or is its 'import' missing?)";
    error(loc, "Unknown type '" + n + "'" + hint);
}

void SemanticAnalyzer::checkCondition(Expr* cond, const char* what, const Token& loc) {
    if (!cond) return;
    Type ct = typeOf(cond);
    if (ct.kind != TypeKind::Bool && ct.kind != TypeKind::Unknown && ct.kind != TypeKind::Null) {
        std::string hint;
        if (ct.kind == TypeKind::Int || ct.kind == TypeKind::Double) hint = " (a number is not a condition: compare it, e.g. x != 0)";
        else if (ct.kind == TypeKind::String) hint = " (compare the string, e.g. s != null or s == \"abc\")";
        error(loc, std::string("Condition of '") + what + "' must be bool, got " + typeToString(ct) + hint);
    }
}

// ---- constant-index bounds check, per function ----
void SemanticAnalyzer::resetFunctionFacts() {
    probes_.clear();
    arrDecls_.clear();
    arrLen_.clear();
    arrMutated_.clear();
}

void SemanticAnalyzer::flushBoundsProbes() {
    for (const auto& p : probes_) {
        auto d = arrDecls_.find(p.name);
        if (d == arrDecls_.end() || d->second != 1 || arrMutated_.count(p.name)) continue;
        if (p.index >= 0 && p.index < p.length) continue;
        warn(p.loc, "Index " + std::to_string(p.index) + " is out of bounds for array '" + p.name +
                    "' (length " + std::to_string(p.length) + "): this access always throws an "
                    "array-out-of-bounds exception at runtime (valid indexes: " +
                    (p.length == 0 ? std::string("none, the array is empty")
                                   : "0.." + std::to_string(p.length - 1)) + ")");
    }
    resetFunctionFacts();
}

// Marks the array variable behind `e` (a plain identifier) as possibly resized (push/pop/assign/alias/passed on).
void SemanticAnalyzer::markMutated(const Expr* e) {
    if (e && e->kind == ExprKind::Ident) arrMutated_.insert(static_cast<const IdentExpr*>(e)->name);
}

// Does every path through `s` end with return / throw ?
bool SemanticAnalyzer::alwaysReturns(const Stmt* s) const {
    if (!s) return false;
    switch (s->kind) {
        case StmtKind::Return:
        case StmtKind::Throw:
            return true;
        case StmtKind::Block:
            for (auto& st : static_cast<const BlockStmt*>(s)->statements)
                if (alwaysReturns(st.get())) return true;
            return false;
        case StmtKind::If: {
            auto* i = static_cast<const IfStmt*>(s);
            return i->elseBranch && alwaysReturns(i->thenBranch.get()) && alwaysReturns(i->elseBranch.get());
        }
        case StmtKind::While: {
            auto* w = static_cast<const WhileStmt*>(s);
            return w->condition && w->condition->kind == ExprKind::Literal &&
                   static_cast<const LiteralExpr*>(w->condition.get())->value == "true";   // while (true)
        }
        case StmtKind::For: {
            auto* f = static_cast<const ForStmt*>(s);
            return !f->condition;                                                          // for (;;)
        }
        case StmtKind::DoWhile:
            return alwaysReturns(static_cast<const DoWhileStmt*>(s)->body.get());
        case StmtKind::Try: {
            auto* t = static_cast<const TryStmt*>(s);
            return alwaysReturns(t->body.get()) && alwaysReturns(t->catchBody.get());
        }
        case StmtKind::Switch: {
            auto* sw = static_cast<const SwitchStmt*>(s);
            bool hasDefault = false;
            for (auto& c : sw->cases) {
                if (!c.value) hasDefault = true;
                bool ends = c.body.empty();
                for (auto& st : c.body) if (alwaysReturns(st.get())) ends = true;
                if (!ends) return false;
            }
            return hasDefault && !sw->cases.empty() && !sw->cases.back().body.empty();
        }
        default:
            return false;
    }
}

void SemanticAnalyzer::checkArguments(const std::string& what, const std::vector<Param>& params,
                                      const std::vector<ExprPtr>& args, const Token& loc) {
    size_t minArgs = 0;
    for (size_t i = 0; i < params.size(); ++i) if (!params[i].defaultValue) minArgs = i + 1;
    if (args.size() < minArgs || args.size() > params.size()) {
        std::string expected = (minArgs == params.size())
            ? std::to_string(params.size())
            : std::to_string(minArgs) + " to " + std::to_string(params.size());
        error(loc, what + " expects " + expected + " argument" + (params.size() == 1 && minArgs == 1 ? "" : "s") +
                   " but " + std::to_string(args.size()) + (args.size() == 1 ? " was" : " were") + " given");
        return;
    }
    for (size_t i = 0; i < args.size(); ++i) {
        Type pt = params[i].type;
        // Skip rigid checks for open type parameters and class-typed formals:
        // - TypeParam (T): inferred at the call site by inferGenericCallType / codegen.
        // - Class / Generic with type args that still mention type parameters: same.
        // - Plain Class name without type args: historical subtyping skip.
        if (pt.kind == TypeKind::TypeParam) continue;
        if (pt.kind == TypeKind::Class && !pt.name.empty() && pt.typeArgs.empty()) continue;
        if (pt.kind == TypeKind::Generic || !pt.typeArgs.empty()) {
            // If any nested argument is still a type parameter, leave checking to inference.
            bool open = false;
            std::function<void(const Type&)> scan = [&](const Type& t) {
                if (t.kind == TypeKind::TypeParam) { open = true; return; }
                if (t.kind == TypeKind::Array && t.element) scan(*t.element);
                for (const auto& a : t.typeArgs) scan(a);
            };
            scan(pt);
            if (open) continue;
        }
        Type at = typeOf(args[i].get());
        if (at.kind == TypeKind::Unknown || pt.kind == TypeKind::Unknown) continue;
        if (!isAssignable(pt, at))
            error(args[i]->location, "Argument " + std::to_string(i + 1) + " of " + what + " has type " +
                  typeToString(at) + " but parameter '" + params[i].name + "' expects " + typeToString(pt) +
                  mismatchHint(pt, at));
    }
}

// Field / method lookup through the class hierarchy.
void SemanticAnalyzer::lookupMember(const std::string& typeName, const std::string& member, MemberInfo& out, int depth) {
    if (depth > 32) { out.unknown = true; return; }
    Symbol* sym = symbols_.resolveType(typeName);
    if (!sym || !sym->declNode) { out.unknown = true; return; }       // built-in or unresolved type
    std::vector<DeclPtr>* members = nullptr;
    std::string base;
    std::vector<std::string> ifaces;
    if (sym->kind == SymbolKind::Class) {
        auto* c = static_cast<ClassDecl*>(sym->declNode);
        members = &c->members; base = c->baseClass; ifaces = c->interfaces;
    } else if (sym->kind == SymbolKind::Struct) {
        members = &static_cast<StructDecl*>(sym->declNode)->members;
    } else if (sym->kind == SymbolKind::Interface) {
        members = &static_cast<InterfaceDecl*>(sym->declNode)->members;
    } else { out.unknown = true; return; }

    for (auto& m : *members) {
        if (m->kind == DeclKind::Field) {
            auto* f = static_cast<FieldDecl*>(m.get());
            out.allNames.push_back(f->name);
            if (f->name == member && !out.found) { out.found = true; out.type = f->type; }
        } else if (m->kind == DeclKind::Method || m->kind == DeclKind::Function) {
            auto* fn = static_cast<FunctionDecl*>(m.get());
            out.allNames.push_back(fn->name);
            if (fn->name == member) { out.found = true; out.methods.push_back(fn); if (out.methods.size() == 1 && out.type.kind == TypeKind::Unknown) out.type = fn->returnType; }
        }
    }
    if (!base.empty()) lookupMember(base, member, out, depth + 1);
    for (const auto& i : ifaces) lookupMember(i, member, out, depth + 1);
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
        case TypeKind::TypeParam:
            return t.name.empty() ? "<named>" : t.name;
        case TypeKind::Generic: {
            std::string s = t.name.empty() ? "<generic>" : t.name;
            if (!t.typeArgs.empty()) {
                s += "<";
                for (size_t i = 0; i < t.typeArgs.size(); ++i) {
                    if (i) s += ", ";
                    s += typeToString(t.typeArgs[i]);
                }
                s += ">";
            }
            return s;
        }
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
        return k == TypeKind::Class || k == TypeKind::Struct || k == TypeKind::Interface
            || k == TypeKind::TypeParam || k == TypeKind::Generic;
    };
    if (isNamed(a.kind) && isNamed(b.kind)) {
        if (a.name != b.name && !a.name.empty() && !b.name.empty()) return false;
        // Compare type arguments for Generic
        if (a.typeArgs.size() != b.typeArgs.size()) return a.typeArgs.empty() || b.typeArgs.empty();
        for (size_t i = 0; i < a.typeArgs.size(); ++i) {
            if (!typesCompatible(a.typeArgs[i], b.typeArgs[i])) return false;
        }
        return true;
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
    // double -> int would silently drop the decimals: refuse it (int -> double is fine)
    if (target.kind == TypeKind::Int && value.kind == TypeKind::Double) return false;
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
            {"nzCharCode", TypeKind::Int}, {"nzFromCharCode", TypeKind::String},
            // Path (nz.io)
            {"nzPathNormalize", TypeKind::String}, {"nzPathJoin", TypeKind::String},
            {"nzPathParent", TypeKind::String}, {"nzPathFileName", TypeKind::String},
            {"nzPathIsAbsolute", TypeKind::Bool}, {"nzPathIsFile", TypeKind::Bool},
            {"nzPathIsDir", TypeKind::Bool}, {"nzPathMkdir", TypeKind::Bool},
            {"nzPathRemove", TypeKind::Bool},
            {"nzPathCwd", TypeKind::String}, {"nzPathAbsolute", TypeKind::String},
            {"nzPathCopy", TypeKind::Bool}, {"nzPathRename", TypeKind::Bool},
            {"nzPathHome", TypeKind::String}, {"nzPathTempDir", TypeKind::String},
            // Process (nz.io)
            {"nzProcSpawn", TypeKind::Int}, {"nzProcIsRunning", TypeKind::Bool},
            {"nzProcWait", TypeKind::Int}, {"nzProcKill", TypeKind::Bool},
            {"nzProcExec", TypeKind::Int}, {"nzProcLastStdout", TypeKind::String},
            {"nzProcLastStderr", TypeKind::String}, {"nzProcGetEnv", TypeKind::String},
            {"nzProcSetEnv", TypeKind::Bool}, {"nzProcCurrentPid", TypeKind::Int},
            // HTTP (nz.io)
            {"nzHttpListen", TypeKind::Int}, {"nzHttpAccept", TypeKind::Int},
            {"nzHttpPeerAddr", TypeKind::String}, {"nzHttpRecv", TypeKind::String},
            {"nzHttpSend", TypeKind::Void}, {"nzHttpClose", TypeKind::Void},
        };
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
        {   // nzPathListDir(path) -> string[]
            Type arr(TypeKind::Array);
            arr.element = std::make_shared<Type>(TypeKind::String);
            Symbol fs(SymbolKind::Function, "nzPathListDir", arr, Token{});
            fs.returnType = arr;
            symbols_.define("nzPathListDir", std::move(fs));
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
            if (!v->type.name.empty()) {
                std::vector<Type> savedArgs = v->type.typeArgs;
                TypeKind savedKind = v->type.kind;
                Type resolved = resolveTypeName(v->type.name);
                if (!savedArgs.empty()) {
                    resolved.typeArgs = savedArgs;
                    if (savedKind == TypeKind::Generic) resolved.kind = TypeKind::Generic;
                }
                v->type = resolved;
            }
            checkTypeExists(v->type, v->location);
            if (v->isConst && !v->initializer)
                error(v->location, "const '" + v->name + "' must be initialized where it is declared (e.g. const int " +
                                   v->name + " = 0;)");
            if (v->initializer) {
                analyzeExpr(v->initializer.get());
                Type it = typeOf(v->initializer.get());
                if (v->type.kind == TypeKind::Unknown && it.kind != TypeKind::Array) v->type = it;
                if (!isAssignable(v->type, it))
                    error(v->initializer->kind == ExprKind::Literal ? v->initializer->location : v->location,
                          "Type mismatch: cannot assign " + typeToString(it) + " to variable '" + v->name +
                          "' of type " + typeToString(v->type) + mismatchHint(v->type, it));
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
void SemanticAnalyzer::analyzeStmt(Stmt* stmt) {
    if (!stmt) return;

    switch (stmt->kind) {
        case StmtKind::Block: {
            auto* b = static_cast<BlockStmt*>(stmt);
            symbols_.pushScope();
            const char* endedBy = nullptr;
            bool warned = false;
            for (auto& s : b->statements) {
                if (endedBy && !warned) {           // one warning per block is enough
                    warn(s->location, std::string("Unreachable code: this statement can never run (it follows '") +
                                      endedBy + "')");
                    warned = true;
                }
                analyzeStmt(s.get());
                if (!endedBy) {
                    if (s->kind == StmtKind::Return)        endedBy = "return";
                    else if (s->kind == StmtKind::Break)    endedBy = "break";
                    else if (s->kind == StmtKind::Continue) endedBy = "continue";
                    else if (s->kind == StmtKind::Throw)    endedBy = "throw";
                }
            }
            symbols_.popScope();
            break;
        }
        case StmtKind::VarDecl: {
            auto* v = static_cast<VarDeclStmt*>(stmt);
            // Resolve type while preserving generic type arguments (List<string> must keep [string]).
            if (!v->type.name.empty() || v->type.kind == TypeKind::Class || v->type.kind == TypeKind::Generic) {
                std::vector<Type> savedArgs = v->type.typeArgs;
                TypeKind savedKind = v->type.kind;
                Type resolved = resolveTypeName(v->type.name.empty() ? typeToString(v->type) : v->type.name);
                if (!savedArgs.empty()) {
                    resolved.typeArgs = savedArgs;
                    // Keep Generic spelling when the declaration had type arguments.
                    if (savedKind == TypeKind::Generic) resolved.kind = TypeKind::Generic;
                    else if (resolved.kind == TypeKind::Class || resolved.kind == TypeKind::Struct ||
                             resolved.kind == TypeKind::Interface)
                        resolved.kind = savedKind == TypeKind::Generic ? TypeKind::Generic : resolved.kind;
                }
                v->type = resolved;
            }
            for (Type* t = &v->type; t->kind == TypeKind::Array && t->element; t = t->element.get()) {
                if (!t->element->name.empty()) {
                    std::vector<Type> elArgs = t->element->typeArgs;
                    TypeKind elKind = t->element->kind;
                    *t->element = resolveTypeName(t->element->name);
                    if (!elArgs.empty()) {
                        t->element->typeArgs = elArgs;
                        if (elKind == TypeKind::Generic) t->element->kind = TypeKind::Generic;
                    }
                }
            }

            checkTypeExists(v->type, v->location);
            if (v->type.kind == TypeKind::Unknown && v->initializer) {   // const x = expr;
                Type inferred = typeOf(v->initializer.get());
                if (inferred.kind != TypeKind::Array) v->type = inferred;
            }
            if (v->isConst && !v->initializer)
                error(v->location, "const '" + v->name + "' must be initialized where it is declared (e.g. const int " +
                                   v->name + " = 0;)");
            Symbol sym(SymbolKind::Variable, v->name, v->type, v->location);
            sym.isConst = v->isConst;
            sym.initialized = (v->initializer != nullptr) || true; // language default → null
            if (!symbols_.define(v->name, sym)) {
                Symbol* prev = symbols_.resolve(v->name);
                error(v->location, "Redeclaration of '" + v->name + "' in the same scope" +
                      (prev && prev->location.line > 0 ? " (first declared at line " + std::to_string(prev->location.line) + ")" : ""));
            }
            arrDecls_[v->name]++;

            if (v->initializer) {
                analyzeExpr(v->initializer.get());
                Type it = typeOf(v->initializer.get());
                const Expr* in = v->initializer.get();
                const bool unknownDeclared = v->type.kind == TypeKind::Class && !v->type.name.empty() &&
                                             !symbols_.resolveType(v->type.name);
                if (!unknownDeclared && !isAssignable(v->type, it)) {
                    bool atValue = in->kind == ExprKind::Literal || in->kind == ExprKind::Ident ||
                                   in->kind == ExprKind::ArrayLiteral || in->kind == ExprKind::Construct;
                    error(atValue ? in->location : v->location,
                          "Type mismatch: cannot assign " + typeToString(it) + " to variable '" + v->name +
                          "' of type " + typeToString(v->type) + mismatchHint(v->type, it));
                }
                // facts for the constant-index check
                if (v->type.kind == TypeKind::Array && in->kind == ExprKind::ArrayLiteral)
                    arrLen_[v->name] = static_cast<long long>(static_cast<const ArrayLiteralExpr*>(in)->elements.size());
                else if (in->kind == ExprKind::Ident && static_cast<const IdentExpr*>(in)->name.rfind("__nz_fe_arr_", 0) != 0)
                    markMutated(in);       // `int[] b = a;` : b may resize a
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
            checkCondition(i->condition.get(), "if", i->condition->kind == ExprKind::Literal ? i->condition->location : i->location);
            analyzeStmt(i->thenBranch.get());
            if (i->elseBranch) analyzeStmt(i->elseBranch.get());
            break;
        }
        case StmtKind::While: {
            auto* w = static_cast<WhileStmt*>(stmt);
            analyzeExpr(w->condition.get());
            checkCondition(w->condition.get(), "while", w->location);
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
            checkCondition(d->condition.get(), "do-while", d->location);
            break;
        }
        case StmtKind::For: {
            auto* f = static_cast<ForStmt*>(stmt);
            symbols_.pushScope();
            if (f->init) analyzeStmt(f->init.get());
            if (f->condition) {
                analyzeExpr(f->condition.get());
                checkCondition(f->condition.get(), "for", f->location);
            }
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
                        error(r->value->kind == ExprKind::Literal ? r->value->location : r->location,
                              "Return type mismatch: expected " + typeToString(currentFunction_->returnType) +
                              ", got " + typeToString(rt) + mismatchHint(currentFunction_->returnType, rt));
                    }
                } else if (currentFunction_ && currentFunction_->returnType.kind == TypeKind::Void) {
                    error(r->location, "Function '" + currentFunction_->name + "' is void: it cannot return a value");
                }
            } else if (currentFunction_ && currentFunction_->returnType.kind != TypeKind::Void) {
                error(r->location, "Function '" + currentFunction_->name + "' must return a " +
                      typeToString(currentFunction_->returnType) + " value: write 'return <value>;'");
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
            checkTypeExists(t->catchType, t->location);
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
                    std::string hint;
                    const std::string& n = id->name;
                    if (n == "print" || n == "println" || n == "printf" || n == "echo" || n == "puts" ||
                        n == "printLn" || n == "writeln" || n == "writeLine" || n == "console")
                        hint = " (to print, use write(...))";
                    else if (n == "scan" || n == "input" || n == "scanf" || n == "gets" || n == "cin")
                        hint = " (to read a line from the keyboard, use readLine())";
                    else if (n == "None" || n == "nil" || n == "NULL" || n == "undefined")
                        hint = " (the empty value is written null)";
                    else {
                        std::string s = suggestName(n);
                        if (!s.empty()) hint = " (did you mean '" + s + "'?)";
                    }
                    error(id->location, std::string(calleeContext_ ? "Undefined function '" : "Undefined identifier '") +
                                        n + "'" + hint);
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
            {
                Type ot = typeOf(u->operand.get());
                const std::string opName = u->location.lexeme;
                if (isKnownPrimitive(ot)) {
                    if (u->op == TokenType::Not && ot.kind != TypeKind::Bool)
                        error(u->location, "Operator '!' needs a bool operand, got " + typeToString(ot) +
                                           (isNumeric(ot) ? " (compare it instead, e.g. x == 0)" : ""));
                    else if (u->op == TokenType::Minus && !isNumeric(ot))
                        error(u->location, "Operator '-' needs a number, got " + typeToString(ot));
                    else if (u->op == TokenType::BitNot && ot.kind != TypeKind::Int)
                        error(u->location, "Operator '~' needs an int, got " + typeToString(ot));
                    else if ((u->op == TokenType::PlusPlus || u->op == TokenType::MinusMinus) && !isNumeric(ot))
                        error(u->location, "Operator '" + opName + "' needs a number variable, got " + typeToString(ot));
                }
            }
            break;
        }
        case ExprKind::Binary: {
            auto* b = static_cast<BinaryExpr*>(expr);
            analyzeExpr(b->left.get());
            analyzeExpr(b->right.get());
            // Simple type check for arithmetic
            Type lt = typeOf(b->left.get());
            Type rt = typeOf(b->right.get());
            const std::string op = b->location.lexeme;
            auto bad = [&](const std::string& why) {
                error(b->location, "Operator '" + op + "' cannot be applied to " + typeToString(lt) + " and " +
                                   typeToString(rt) + (why.empty() ? "" : ": " + why));
            };
            const bool lk = isKnownPrimitive(lt), rk = isKnownPrimitive(rt);
            switch (b->op) {
                case TokenType::Plus:
                    if (lk && rk && lt.kind != TypeKind::String && rt.kind != TypeKind::String &&
                        !(isNumeric(lt) && isNumeric(rt)))
                        bad("'+' adds numbers or concatenates strings");
                    break;
                case TokenType::Minus: case TokenType::Star: case TokenType::Slash: case TokenType::Percent:
                    if ((lk && !isNumeric(lt)) || (rk && !isNumeric(rt)))
                        bad("both operands must be numbers" +
                            std::string(lt.kind == TypeKind::String || rt.kind == TypeKind::String
                                        ? " (convert a string with parseInt / parseDouble)" : ""));
                    break;
                case TokenType::Lt: case TokenType::Le: case TokenType::Gt: case TokenType::Ge:
                    if (lk && rk && !((isNumeric(lt) && isNumeric(rt)) ||
                                      (lt.kind == TypeKind::String && rt.kind == TypeKind::String)))
                        bad("compare two numbers or two strings");
                    break;
                case TokenType::AndAnd: case TokenType::OrOr:
                    if ((lk && lt.kind != TypeKind::Bool) || (rk && rt.kind != TypeKind::Bool))
                        bad("both sides must be bool (use a comparison such as x != 0)");
                    break;
                case TokenType::EqEq: case TokenType::NotEq:
                    if (lk && rk && !typesCompatible(lt, rt))
                        error(b->location, "Cannot compare " + typeToString(lt) + " with " + typeToString(rt) +
                                           " using '" + op + "': the types are different");
                    break;
                case TokenType::BitAnd: case TokenType::BitOr: case TokenType::BitXor:
                    if ((lk && rk) && !((lt.kind == TypeKind::Int && rt.kind == TypeKind::Int) ||
                                        (lt.kind == TypeKind::Bool && rt.kind == TypeKind::Bool)))
                        bad("bitwise operators work on two ints");
                    break;
                case TokenType::Shl: case TokenType::Shr:
                    if ((lk && lt.kind != TypeKind::Int) || (rk && rt.kind != TypeKind::Int))
                        bad("shift operators work on ints");
                    break;
                default: break;
            }
            // constant division by zero: it always throws at runtime
            if ((b->op == TokenType::Slash || b->op == TokenType::Percent) && b->right->kind == ExprKind::Literal) {
                auto* lit = static_cast<LiteralExpr*>(b->right.get());
                if (lit->litKind == LiteralExpr::LitKind::Int || lit->litKind == LiteralExpr::LitKind::Double) {
                    try {
                        if (std::stod(lit->value) == 0.0)
                            warn(b->location, "Division by zero: this operation always throws 'division by zero' at runtime");
                    } catch (...) {}
                }
            }
            break;
        }
        case ExprKind::Assign: {
            auto* a = static_cast<AssignExpr*>(expr);
            analyzeExpr(a->target.get());
            analyzeExpr(a->value.get());
            checkConstAssignment(a->target.get(), a->location);
            markMutated(a->target.get());          // `a = [...]` changes the length of array `a`
            if (a->value->kind == ExprKind::Ident) markMutated(a->value.get());   // alias

            Type tt = typeOf(a->target.get());
            Type vt = typeOf(a->value.get());
            if (!isAssignable(tt, vt)) {
                bool atValue = a->value->kind == ExprKind::Literal || a->value->kind == ExprKind::Ident;
                std::string what = a->target->kind == ExprKind::Ident
                    ? " to variable '" + static_cast<IdentExpr*>(a->target.get())->name + "' of type "
                    : " to a target of type ";
                error(atValue ? a->value->location : a->location,
                      "Cannot assign " + typeToString(vt) + what + typeToString(tt) + mismatchHint(tt, vt));
            }
            if ((a->location.type == TokenType::SlashEq || a->location.type == TokenType::PercentEq) &&
                a->value->kind == ExprKind::Literal) {
                auto* lit = static_cast<LiteralExpr*>(a->value.get());
                if (lit->litKind == LiteralExpr::LitKind::Int || lit->litKind == LiteralExpr::LitKind::Double) {
                    try {
                        if (std::stod(lit->value) == 0.0)
                            warn(a->location, "Division by zero: this operation always throws 'division by zero' at runtime");
                    } catch (...) {}
                }
            }
            break;
        }
        case ExprKind::Call: {
            auto* c = static_cast<CallExpr*>(expr);
            bool calleeDone = false;
            if (c->callee->kind == ExprKind::Ident) {
                auto* id = static_cast<IdentExpr*>(c->callee.get());
                if (!symbols_.resolve(id->name) && !symbols_.resolveType(id->name)) {
                    // reuse the identifier message, worded as a function
                    calleeContext_ = true;
                    analyzeExpr(c->callee.get());
                    calleeContext_ = false;
                    calleeDone = true;
                }
            }
            if (!calleeDone) analyzeExpr(c->callee.get());
            for (auto& arg : c->args) {
                analyzeExpr(arg.get());
                markMutated(arg.get());            // an array passed to a function may be resized there
            }
            if (c->callee->kind == ExprKind::Member)
                markMutated(static_cast<MemberExpr*>(c->callee.get())->object.get());   // a.push(...), a.pop()
            if (c->callee->kind == ExprKind::Member) {
                auto* cm = static_cast<MemberExpr*>(c->callee.get());
                Type at = typeOf(cm->object.get());
                if (at.kind == TypeKind::Array) {
                    const std::string& f = cm->member;
                    const size_t n = c->args.size();
                    const std::string arrName = typeToString(at);
                    if (f == "push" || f == "add") {
                        if (n != 1) error(c->location, arrName + "." + f + "() takes exactly one argument (the element to append) but " +
                                                       std::to_string(n) + " were given");
                        else if (at.element) {
                            Type vt = typeOf(c->args[0].get());
                            if (vt.kind != TypeKind::Unknown && at.element->kind != TypeKind::Unknown && !isAssignable(*at.element, vt))
                                error(c->args[0]->location, "Cannot " + f + " " + typeToString(vt) + " to " + arrName +
                                      ": the elements are " + typeToString(*at.element) + mismatchHint(*at.element, vt));
                        }
                    } else if (f == "pop") {
                        if (n != 0) error(c->location, arrName + ".pop() takes no argument (it removes and returns the last element)");
                    } else if (f == "remove") {
                        if (n != 1) error(c->location, arrName + ".remove() takes exactly one argument (the index) but " +
                                                       std::to_string(n) + " were given");
                        else {
                            Type it = typeOf(c->args[0].get());
                            if (it.kind != TypeKind::Int && it.kind != TypeKind::Unknown)
                                error(c->args[0]->location, arrName + ".remove() needs an int index, got " + typeToString(it));
                        }
                    } else if (f == "length" || f == "isEmpty") {
                        if (n != 0) error(c->location, arrName + "." + f + "() takes no argument");
                    }
                }
            }

            if (c->callee->kind == ExprKind::Ident) {
                auto* id = static_cast<IdentExpr*>(c->callee.get());
                Symbol* s = symbols_.resolve(id->name);
                if (s && s->kind == SymbolKind::Function) {
                    if (s->declNode && s->declNode->kind == DeclKind::Function) {
                        auto* fn = static_cast<FunctionDecl*>(s->declNode);
                        checkArguments("function " + signatureOf(fn->name, fn->params), fn->params, c->args, c->location);
                    } else if (id->name == "write") {
                        if (c->args.size() != 1)
                            error(c->location, "write() takes exactly one argument but " + std::to_string(c->args.size()) +
                                  " were given (build the text with interpolation: write(\"a={a}, b={b}\"))");
                    } else if (id->name == "readLine") {
                        if (!c->args.empty()) error(c->location, "readLine() takes no argument");
                    } else if (id->name == "parseInt" || id->name == "parseDouble") {
                        const size_t maxArgs = id->name == "parseInt" ? 2 : 1;      // parseInt(text, Base.Hex)
                        if (c->args.empty() || c->args.size() > maxArgs)
                            error(c->location, id->name + "() takes " + (maxArgs == 2 ? "the string to convert and an optional base (Base.Bin / Oct / Dec / Hex)"
                                                                                       : "exactly one argument (the string to convert)"));
                        else {
                            Type at = typeOf(c->args[0].get());
                            if (at.kind != TypeKind::String && at.kind != TypeKind::Unknown && at.kind != TypeKind::Null)
                                error(c->args[0]->location, id->name + "() needs a string, got " + typeToString(at));
                        }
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
            {   // arrays: length, isEmpty, push, add, pop, remove
                Type at = typeOf(m->object.get());
                if (at.kind == TypeKind::Array) {
                    static const std::vector<std::string> arrayMembers = {"length", "isEmpty", "push", "add", "pop", "remove"};
                    if (std::find(arrayMembers.begin(), arrayMembers.end(), m->member) == arrayMembers.end()) {
                        std::string s = closest(m->member, arrayMembers);
                        error(m->location, "Arrays have no member '" + m->member + "' (available: length, isEmpty, push, add, pop, remove)" +
                                           (s.empty() ? "" : " - did you mean '" + s + "'?"));
                    }
                }
            }
            {   // field / method existence on user-defined classes and structs
                Type ot = typeOf(m->object.get());
                if ((ot.kind == TypeKind::Class || ot.kind == TypeKind::Struct) && !ot.name.empty()) {
                    MemberInfo mi;
                    lookupMember(ot.name, m->member, mi);
                    if (!mi.found && !mi.unknown) {
                        std::string s = closest(m->member, mi.allNames);
                        error(m->location, "'" + ot.name + "' has no member '" + m->member + "'" +
                                           (s.empty() ? "" : " (did you mean '" + s + "'?)"));
                    }
                }
            }
            break;
        }
        case ExprKind::Index: {
            auto* i = static_cast<IndexExpr*>(expr);
            analyzeExpr(i->object.get());
            analyzeExpr(i->index.get());
            Type ot = typeOf(i->object.get());
            if (ot.kind != TypeKind::Array && ot.kind != TypeKind::Map &&
                ot.kind != TypeKind::Unknown && ot.kind != TypeKind::String) {
                error(i->location, "Cannot index type " + typeToString(ot) + ": only arrays and strings can be indexed with [...]");
            }
            if (ot.kind == TypeKind::Array || ot.kind == TypeKind::String) {
                Type it = typeOf(i->index.get());
                if (it.kind != TypeKind::Int && it.kind != TypeKind::Unknown && it.kind != TypeKind::Null)
                    error(i->index->location.line ? i->index->location : i->location,
                          std::string(ot.kind == TypeKind::Array ? "Array" : "String") + " index must be an int, got " +
                          typeToString(it));
            }
            // constant index on an array literal variable: remember it, decided when the function ends
            if (ot.kind == TypeKind::Array && i->object->kind == ExprKind::Ident) {
                const std::string& name = static_cast<IdentExpr*>(i->object.get())->name;
                auto len = arrLen_.find(name);
                if (len != arrLen_.end()) {
                    const Expr* ix = i->index.get();
                    bool neg = false;
                    if (ix->kind == ExprKind::Unary && static_cast<const UnaryExpr*>(ix)->op == TokenType::Minus) {
                        neg = true;
                        ix = static_cast<const UnaryExpr*>(ix)->operand.get();
                    }
                    if (ix->kind == ExprKind::Literal &&
                        static_cast<const LiteralExpr*>(ix)->litKind == LiteralExpr::LitKind::Int) {
                        try {
                            unsigned long long uv = 0; int lb = 10;
                            if (!parseIntLiteral(static_cast<const LiteralExpr*>(ix)->value, uv, lb)) throw 1;
                            long long v = static_cast<long long>(uv);
                            probes_.push_back({name, neg ? -v : v, len->second, i->index->location.line ? i->index->location : i->location});
                        } catch (...) {}
                    }
                }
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
            if (t && t->kind == SymbolKind::Class && t->declNode) {
                auto* cd = static_cast<ClassDecl*>(t->declNode);
                std::vector<ConstructorDecl*> ctors;
                for (auto& m : cd->members)
                    if (m->kind == DeclKind::Constructor) ctors.push_back(static_cast<ConstructorDecl*>(m.get()));
                auto fits = [&](ConstructorDecl* k) {
                    size_t minA = 0;
                    for (size_t i = 0; i < k->params.size(); ++i) if (!k->params[i].defaultValue) minA = i + 1;
                    return n->args.size() >= minA && n->args.size() <= k->params.size();
                };
                if (ctors.empty()) {
                    if (!n->args.empty())
                        error(n->location, "Class '" + n->typeName + "' has no constructor taking arguments: it is called with " +
                                           std::to_string(n->args.size()) + " (write " + n->typeName + "() or add a constructor)");
                } else if (std::none_of(ctors.begin(), ctors.end(), fits)) {
                    std::string avail;
                    for (auto* k : ctors) avail += (avail.empty() ? "" : ", ") + signatureOf(n->typeName, k->params);
                    error(n->location, "No constructor of '" + n->typeName + "' takes " + std::to_string(n->args.size()) +
                                       " argument" + (n->args.size() == 1 ? "" : "s") + " (available: " + avail + ")");
                } else if (ctors.size() == 1) {
                    checkArguments("constructor " + signatureOf(n->typeName, ctors[0]->params), ctors[0]->params, n->args, n->location);
                }
            }
            break;
        }
        case ExprKind::Ternary: {
            auto* t = static_cast<TernaryExpr*>(expr);
            analyzeExpr(t->cond.get());
            checkCondition(t->cond.get(), "?:", t->location);
            analyzeExpr(t->thenExpr.get());
            analyzeExpr(t->elseExpr.get());
            break;
        }
        case ExprKind::ArrayLiteral: {
            auto* a = static_cast<ArrayLiteralExpr*>(expr);
            for (auto& e : a->elements) analyzeExpr(e.get());
            Type first;
            for (size_t k = 0; k < a->elements.size(); ++k) {
                Type et = typeOf(a->elements[k].get());
                if (!isKnownPrimitive(et)) continue;
                if (!isKnownPrimitive(first)) { first = et; continue; }
                if (!(first.kind == et.kind || (isNumeric(first) && isNumeric(et))))
                    error(a->elements[k]->location, "Array elements must all have the same type: this one is " +
                          typeToString(et) + " but the array holds " + typeToString(first));
            }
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

// ------------------------------------------------------------
// Generic free functions: the type of  identity(42)  is int, not T.
// T is inferred from the arguments (T, T[], List<T>, nested...). If a type parameter
// cannot be inferred the result is Unknown (codegen reports the real diagnostic).
// ------------------------------------------------------------
namespace {
bool isTypeParamRef(const Type& t, const std::vector<std::string>& tps) {
    if (t.kind != TypeKind::TypeParam && t.kind != TypeKind::Class) return false;
    if (!t.typeArgs.empty()) return false;
    return std::find(tps.begin(), tps.end(), t.name) != tps.end();
}

void unifyGeneric(const Type& param, const Type& arg, const std::vector<std::string>& tps,
                  std::map<std::string, Type>& out) {
    if (arg.kind == TypeKind::Unknown || arg.kind == TypeKind::Null) return;
    if (isTypeParamRef(param, tps)) {
        out.emplace(param.name, arg);            // first binding wins
        return;
    }
    if (param.kind == TypeKind::Array && param.element) {
        if (arg.kind == TypeKind::Array && arg.element) unifyGeneric(*param.element, *arg.element, tps, out);
        return;
    }
    if (!param.typeArgs.empty() && param.name == arg.name && param.typeArgs.size() == arg.typeArgs.size()) {
        for (size_t i = 0; i < param.typeArgs.size(); ++i)
            unifyGeneric(param.typeArgs[i], arg.typeArgs[i], tps, out);
    }
}

Type substituteGeneric(const Type& t, const std::vector<std::string>& tps,
                       const std::map<std::string, Type>& map, bool& unresolved) {
    if (isTypeParamRef(t, tps)) {
        auto it = map.find(t.name);
        if (it == map.end()) { unresolved = true; return Type(TypeKind::Unknown); }
        return it->second;
    }
    Type r = t;
    if (t.kind == TypeKind::Array && t.element)
        r.element = std::make_shared<Type>(substituteGeneric(*t.element, tps, map, unresolved));
    for (size_t i = 0; i < t.typeArgs.size(); ++i)
        r.typeArgs[i] = substituteGeneric(t.typeArgs[i], tps, map, unresolved);
    return r;
}
} // namespace

Type SemanticAnalyzer::inferGenericCallType(const FunctionDecl* fn, const CallExpr* call) {
    std::map<std::string, Type> bound;
    const size_t n = std::min(fn->params.size(), call->args.size());
    for (size_t i = 0; i < n; ++i)
        unifyGeneric(fn->params[i].type, typeOf(call->args[i].get()), fn->typeParams, bound);
    bool unresolved = false;
    Type r = substituteGeneric(fn->returnType, fn->typeParams, bound, unresolved);
    return unresolved ? Type(TypeKind::Unknown) : r;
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
                    unsigned long long n = 0;
                    int base = 10;
                    bool tooBig = !parseIntLiteral(v, n, base) || n > (base == 10 ? 2147483647ULL : 4294967295ULL);
                    if (tooBig) error(l->location, "Integer literal '" + v + "' is out of range for int (max " +
                                      (base == 10 ? "2147483647" : "FFFFFFFFh") + ")");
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
            Type rt = typeOf(b->right.get());
            if (b->op == TokenType::Plus && (lt.kind == TypeKind::String || rt.kind == TypeKind::String))
                return makeBuiltin(TypeKind::String);                    // "a" + 1  /  1 + "a"
            if (isNumeric(lt) && isNumeric(rt))
                return makeBuiltin(lt.kind == TypeKind::Double || rt.kind == TypeKind::Double
                                   ? TypeKind::Double : TypeKind::Int);  // 1 + 2.5 is a double
            if (lt.kind == TypeKind::Unknown || rt.kind == TypeKind::Unknown) {
                // one side unknown: only claim a type when the known side already decides it
                if (lt.kind == TypeKind::Double || rt.kind == TypeKind::Double) return makeBuiltin(TypeKind::Double);
                return makeBuiltin(TypeKind::Unknown);
            }
            return lt;
        }
        case ExprKind::Unary: {
            auto* u = static_cast<const UnaryExpr*>(expr);
            if (u->op == TokenType::Not) return makeBuiltin(TypeKind::Bool);
            return typeOf(u->operand.get());
        }
        case ExprKind::Assign:
            return typeOf(static_cast<const AssignExpr*>(expr)->value.get());
        case ExprKind::Call: {
            auto* c = static_cast<const CallExpr*>(expr);
            if (c->callee->kind == ExprKind::Ident) {
                Symbol* s = symbols_.resolve(static_cast<const IdentExpr*>(c->callee.get())->name);
                if (s && s->kind == SymbolKind::Function) {
                    if (s->declNode && s->declNode->kind == DeclKind::Function) {
                        auto* fn = static_cast<const FunctionDecl*>(s->declNode);
                        if (!fn->typeParams.empty()) return inferGenericCallType(fn, c);
                    }
                    return s->returnType;
                }
            } else if (c->callee->kind == ExprKind::Member) {
                auto* m = static_cast<const MemberExpr*>(c->callee.get());
                Type ot = typeOf(m->object.get());
                if (ot.kind == TypeKind::Array) {
                    if (m->member == "pop" && ot.element) return *ot.element;
                    if (m->member == "push" || m->member == "add" || m->member == "remove") return makeBuiltin(TypeKind::Void);
                    if (m->member == "length") return makeBuiltin(TypeKind::Int);
                    if (m->member == "isEmpty") return makeBuiltin(TypeKind::Bool);
                    return makeBuiltin(TypeKind::Unknown);
                }
                if ((ot.kind == TypeKind::Class || ot.kind == TypeKind::Struct) && !ot.name.empty()) {
                    MemberInfo mi;
                    lookupMember(ot.name, m->member, mi);
                    // only when every overload with this argument count agrees on the return type
                    Type rt; bool have = false, conflict = false;
                    for (FunctionDecl* fn : mi.methods) {
                        size_t minA = 0;
                        for (size_t i = 0; i < fn->params.size(); ++i) if (!fn->params[i].defaultValue) minA = i + 1;
                        if (c->args.size() < minA || c->args.size() > fn->params.size()) continue;
                        if (!have) { rt = fn->returnType; have = true; }
                        else if (typeToString(rt) != typeToString(fn->returnType)) conflict = true;
                    }
                    if (have && !conflict && !mi.unknown) return rt;
                }
            }
            return makeBuiltin(TypeKind::Unknown);
        }
        case ExprKind::Member: {
            auto* m = static_cast<const MemberExpr*>(expr);
            Type ot = typeOf(m->object.get());
            if (ot.kind == TypeKind::Array) {
                if (m->member == "length") return makeBuiltin(TypeKind::Int);
                if (m->member == "isEmpty") return makeBuiltin(TypeKind::Bool);
            }
            if ((ot.kind == TypeKind::Class || ot.kind == TypeKind::Struct) && !ot.name.empty()) {
                MemberInfo mi;
                lookupMember(ot.name, m->member, mi);
                if (mi.found && mi.methods.empty() && !mi.unknown) return mi.type;     // a field
            }
            return makeBuiltin(TypeKind::Unknown);
        }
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
            Type a = typeOf(t->thenExpr.get());
            Type b = typeOf(t->elseExpr.get());
            if (a.kind == TypeKind::Null) return b;
            if (isNumeric(a) && isNumeric(b) && a.kind != b.kind) return makeBuiltin(TypeKind::Double);
            return a;
        }
        case ExprKind::ArrayLiteral: {
            auto* al = static_cast<const ArrayLiteralExpr*>(expr);
            Type t(TypeKind::Array);
            Type elem(TypeKind::Unknown);
            for (auto& e : al->elements) {
                Type et = typeOf(e.get());
                if (et.kind == TypeKind::Array) {                  // [[1, 2], [3]] : array of arrays
                    if (elem.kind == TypeKind::Unknown) elem = et;
                    continue;
                }
                if (!isKnownPrimitive(et)) { elem = Type(TypeKind::Unknown); break; }
                if (elem.kind == TypeKind::Unknown) elem = et;
                else if (elem.kind != et.kind) {
                    if (isNumeric(elem) && isNumeric(et)) elem = Type(TypeKind::Double);
                    else { elem = Type(TypeKind::Unknown); break; }          // mixed: reported elsewhere
                }
            }
            t.element = std::make_shared<Type>(elem);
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
