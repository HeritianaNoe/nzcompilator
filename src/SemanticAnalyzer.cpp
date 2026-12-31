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
    if (Diagnostics::immediate() && msg.find("[note]") == std::string::npos) {
        std::cerr << errors_.back().format("error") << "\n";
        Diagnostics::errorReported();
    }
}

void SemanticAnalyzer::warn(const Token& loc, const std::string& msg) {
    if (!diagKeys_.insert(diagKey("W", loc, msg)).second) return;
    warnings_.push_back({loc, msg});
}

size_t editDistance(const std::string& a, const std::string& b) {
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
std::string closest(const std::string& name, const std::vector<std::string>& candidates) {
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
    if (value.kind == TypeKind::Null &&
        (target.kind == TypeKind::Int || target.kind == TypeKind::Double || target.kind == TypeKind::Bool))
        return " (" + typeToString(target) + " is never null: only strings, arrays and objects can be null; "
               "a number or bool always has a value, 0 / 0.0 / false by default)";
    if (target.kind == TypeKind::Int && value.kind == TypeKind::Double)
        return " (a double would lose its decimals: declare the variable as double)";
    if (isNumeric(target) && value.kind == TypeKind::String)
        return " (a string is not a number: use s.parseInt() / s.parseDouble() to convert it)";
    if (target.kind == TypeKind::String && (value.kind == TypeKind::Int || value.kind == TypeKind::Double ||
                                            value.kind == TypeKind::Bool))
        return " (use x.toString() to convert a value to a string)";
    if (target.kind == TypeKind::Bool && isNumeric(value))
        return " (a number is not a bool: use a comparison such as x != 0)";
    if (isNumeric(target) && value.kind == TypeKind::Bool)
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
            error(loc, "Unknown generic type '" + b->name + "'" +
                       (systemHint(b->name).empty() ? " (is the class declared, or is its 'import' missing?)" : systemHint(b->name)));
        }
        for (const auto& arg : b->typeArgs) checkTypeExists(arg, loc);
        return;
    }
    if (b->kind != TypeKind::Class || b->name.empty() || symbols_.resolveType(b->name)) return;
    const std::string& n = b->name;
    std::string hint;
    if (n == "String" || n == "str" || n == "char" || n == "Char" || n == "Character") hint = " (the string type is 'string', in lowercase)";
    else if (n == "boolean" || n == "Boolean" || n == "Bool") hint = " (the boolean type is 'bool')";
    else if (n == "Int" || n == "Integer" || n == "long" || n == "Long" || n == "short" || n == "byte" ||
             n == "int32" || n == "int64" || n == "int8" || n == "int16" || n == "int128")
        hint = " (the only integer type is 'int'; its value may be 32- or 64-bit wide)";
    else if (n == "float" || n == "Float" || n == "Double" || n == "Number" || n == "num") hint = " (the decimal type is 'double')";
    else if (n == "object" || n == "Object" || n == "any" || n == "Any")
        hint = " (there is no universal type: declare an interface or a base class)";
    else if (n == "List" || n == "ArrayList" || n == "Array")
        hint = " (use List<T> from nz.collections, or arrays Type[] e.g. int[] values)";
    else hint = " (is the class declared, or is its 'import' missing?)";
    if (!systemHint(n).empty()) hint = systemHint(n);
    error(loc, "Unknown type '" + n + "'" + hint);
}

void SemanticAnalyzer::checkCondition(Expr* cond, const char* what, const Token& loc) {
    if (!cond) return;
    Type ct = typeOf(cond);
    if (ct.kind != TypeKind::Bool && ct.kind != TypeKind::Unknown && ct.kind != TypeKind::Null) {
        std::string hint;
        if (isNumeric(ct)) hint = " (a number is not a condition: compare it, e.g. x != 0)";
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
// Does `s` contain a 'break' that leaves the loop around it (not one of a nested loop / switch)?
static bool breaksOut(const Stmt* s) {
    if (!s) return false;
    switch (s->kind) {
        case StmtKind::Break: return true;
        case StmtKind::Block:
            for (auto& st : static_cast<const BlockStmt*>(s)->statements)
                if (breaksOut(st.get())) return true;
            return false;
        case StmtKind::If: {
            auto* i = static_cast<const IfStmt*>(s);
            return breaksOut(i->thenBranch.get()) || breaksOut(i->elseBranch.get());
        }
        case StmtKind::Try: {
            auto* t = static_cast<const TryStmt*>(s);
            return breaksOut(t->body.get()) || breaksOut(t->catchBody.get()) || breaksOut(t->finallyBody.get());
        }
        default: return false;
    }
}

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
                   static_cast<const LiteralExpr*>(w->condition.get())->value == "true" && !breaksOut(w->body.get());   // while (true)
        }
        case StmtKind::For: {
            auto* f = static_cast<const ForStmt*>(s);
            return !f->condition && !breaksOut(f->body.get());                            // for (;;)
        }
        case StmtKind::DoWhile:
            return alwaysReturns(static_cast<const DoWhileStmt*>(s)->body.get());
        case StmtKind::Try: {
            auto* t = static_cast<const TryStmt*>(s);
            if (alwaysReturns(t->finallyBody.get())) return true;      // a finally that returns / throws ends every path
            return alwaysReturns(t->body.get()) && (!t->catchBody || alwaysReturns(t->catchBody.get()));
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
    std::string ownerName;
    if (sym->kind == SymbolKind::Class) {
        auto* c = static_cast<ClassDecl*>(sym->declNode);
        members = &c->members; base = c->baseClass; ifaces = c->interfaces; ownerName = c->name;
    } else if (sym->kind == SymbolKind::Struct) {
        members = &static_cast<StructDecl*>(sym->declNode)->members;
    } else if (sym->kind == SymbolKind::Interface) {
        auto* idecl = static_cast<InterfaceDecl*>(sym->declNode);
        members = &idecl->members; ifaces = idecl->parents;
    } else { out.unknown = true; return; }

    for (auto& m : *members) {
        if (m->kind == DeclKind::Field) {
            auto* f = static_cast<FieldDecl*>(m.get());
            out.allNames.push_back(f->name);
            if (f->name == member && !out.found) {
                out.found = true; out.type = f->type;
                out.access = f->access; out.owner = ownerName;
            }
        } else if (m->kind == DeclKind::Method || m->kind == DeclKind::Function) {
            auto* fn = static_cast<FunctionDecl*>(m.get());
            out.allNames.push_back(fn->name);
            if (fn->name == member) {
                if (!out.found) { out.access = fn->access; out.owner = ownerName; }
                out.found = true; out.methods.push_back(fn);
                if (out.methods.size() == 1 && out.type.kind == TypeKind::Unknown) out.type = fn->returnType;
            }
        }
    }
    if (!base.empty()) lookupMember(base, member, out, depth + 1);
    for (const auto& i : ifaces) lookupMember(i, member, out, depth + 1);
}

void SemanticAnalyzer::note(const Token& loc, const std::string& msg) {
    // Notes are informational only: never fail analyze() / hasErrors().
    // Stored in warnings_ with a [note] prefix so tests can still print them.
    if (!diagKeys_.insert(diagKey("N", loc, msg)).second) return;
    warnings_.push_back({loc, "[note] " + msg});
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
        case TypeKind::Enum:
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
            || k == TypeKind::Enum || k == TypeKind::TypeParam || k == TypeKind::Generic;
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
        if (isNumeric(a) && isNumeric(b))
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
    if (sym && sym->kind == SymbolKind::Interface && sym->declNode) {      // interface B extends A
        for (const auto& p : static_cast<InterfaceDecl*>(sym->declNode)->parents)
            if (isSubtypeName(syms, p, super, depth + 1)) return true;
        return false;
    }
    if (!sym || sym->kind != SymbolKind::Class || !sym->declNode) return false;
    auto* cls = static_cast<ClassDecl*>(sym->declNode);
    for (const auto& i : cls->interfaces)
        if (isSubtypeName(syms, i, super, depth + 1)) return true;
    return !cls->baseClass.empty() && isSubtypeName(syms, cls->baseClass, super, depth + 1);
}

bool SemanticAnalyzer::derivesFrom(const std::string& sub, const std::string& super) const {
    return isSubtypeName(const_cast<SymbolTable&>(symbols_), sub, super);
}

bool SemanticAnalyzer::canAccess(AccessLevel level, const std::string& owner) const {
    if (level == AccessLevel::Public || owner.empty()) return true;
    if (!currentClass_) return false;
    if (currentClass_->name == owner) return true;
    return level == AccessLevel::Protected && derivesFrom(currentClass_->name, owner);
}

void SemanticAnalyzer::checkMemberAccess(const Token& loc, const std::string& member, AccessLevel level,
                                         const std::string& owner) {
    if (canAccess(level, owner)) return;
    error(loc, "'" + member + "' has " + (level == AccessLevel::Private ? "private" : "protected") +
               " access in '" + owner + "'");
}

bool SemanticAnalyzer::isAssignable(const Type& target, const Type& value) const {
    // int, double and bool have no null value (there is no T? type): only strings, arrays and objects can be null
    if (value.kind == TypeKind::Null &&
        (target.kind == TypeKind::Int || target.kind == TypeKind::Double || target.kind == TypeKind::Bool ||
         target.kind == TypeKind::Void))
        return false;
    // double -> int would silently drop the decimals: refuse it (int -> double is fine)
    if (target.kind == TypeKind::Int && value.kind == TypeKind::Double) return false;
    auto isNamed = [](TypeKind k) {
        return k == TypeKind::Class || k == TypeKind::Struct || k == TypeKind::Interface
            || k == TypeKind::Enum;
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
    systemImported_ = unit.systemImported;
    analyzingFiles_.insert(unit.filename.empty() ? "<main>" : unit.filename);

    // Built-in functions
    {
        Symbol readLineSym(SymbolKind::Function, "readLine", Type(TypeKind::String), Token{});
        readLineSym.returnType = Type(TypeKind::String);
        symbols_.define("readLine", std::move(readLineSym));

        Symbol writeSym(SymbolKind::Function, "write", Type(TypeKind::Void), Token{});
        writeSym.returnType = Type(TypeKind::Void);
        symbols_.define("write", std::move(writeSym));

        const std::pair<const char*, TypeKind> natives[] = {
            {"nzFileWrite", TypeKind::Void},
            {"nzFileRead", TypeKind::String}, {"nzFileExists", TypeKind::Bool},
            {"nzNow", TypeKind::Unknown}, {"nzThrow", TypeKind::Void}, {"nzHash", TypeKind::Int},
            {"nzFileWriteBytes", TypeKind::Void}, {"nzFileSize", TypeKind::Int},
            {"nzRandomHex", TypeKind::String}, {"nzHmacSha256Hex", TypeKind::String},
            {"nzPbkdf2Hex", TypeKind::String},
            {"nzByteLength", TypeKind::Int}, {"nzByteLeft", TypeKind::String}, {"nzCharCode", TypeKind::Int}, {"nzFromCharCode", TypeKind::String},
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
            // Exit (nz.system)
            {"nzExit", TypeKind::Void},
            // HTTP (nz.io)
            {"nzHttpListen", TypeKind::Int}, {"nzHttpAccept", TypeKind::Int},
            {"nzHttpPeerAddr", TypeKind::String}, {"nzHttpRecv", TypeKind::String},
            {"nzHttpSend", TypeKind::Void}, {"nzHttpClose", TypeKind::Void},
            {"nzHttpConnect", TypeKind::Int}, {"nzHttpRecvAll", TypeKind::String},
            {"nzHttpDechunk", TypeKind::String},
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
        {   // nzArgs() -> string[]  (command line, see System.args() in nz.system)
            Type arr(TypeKind::Array);
            arr.element = std::make_shared<Type>(TypeKind::String);
            Symbol fs(SymbolKind::Function, "nzArgs", arr, Token{});
            fs.returnType = arr;
            symbols_.define("nzArgs", std::move(fs));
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
    // (nz.system: Thread, Lock, Future<T> and ThreadPool; without the import they are unknown)
    if (systemImported_)
      for (const char* n : {"Thread", "Lock", "Future", "ThreadPool"})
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
            // Register every free-function overload (same name, different params).
            Symbol fs(SymbolKind::Function, fn->name, fn->returnType, fn->location);
            fs.returnType = fn->returnType;
            fs.params = fn->params;
            fs.declNode = d.get();
            if (!symbols_.define(fn->name, std::move(fs))) {
                // Exact duplicate signature already present – ignore (or could error)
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
        } else if (d->kind == DeclKind::Enum) {
            auto* e = static_cast<EnumDecl*>(d.get());
            if (symbols_.resolveType(e->name)) {
                error(e->location, "Duplicate type name '" + e->name + "'");
            }
            Symbol sym(SymbolKind::Enum, e->name, Type(TypeKind::Enum, e->name), e->location);
            sym.declNode = d.get();
            symbols_.registerType(e->name, std::move(sym));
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
            // Piece[] / Piece[][]: an enum element must be typed as an enum (int), not as a class (pointer)
            for (Type* t = &v->type; t->kind == TypeKind::Array && t->element; t = t->element.get()) {
                Symbol* es = symbols_.resolveType(t->element->name);
                if (es && es->kind == SymbolKind::Enum) t->element->kind = TypeKind::Enum;
            }
            checkTypeExists(v->type, v->location);
            if (v->isConst && !v->initializer)
                error(v->location, "const '" + v->name + "' must be initialized where it is declared (e.g. const int " +
                                   v->name + " = 0;)");
            if (v->initializer) {
                lowerMapLiteral(v->type, v->initializer);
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
        case DeclKind::Enum:
            analyzeEnum(static_cast<EnumDecl*>(decl));
            break;
        case DeclKind::Function:
            analyzeFunction(static_cast<FunctionDecl*>(decl), false);
            break;
        default:
            break;
    }
}


} // namespace nz
