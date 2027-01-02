#include "SemanticAnalyzer.hpp"
#include "Diagnostics.hpp"
#include "IntLiteral.hpp"
#include <algorithm>
#include <map>
#include <set>
#include <sstream>
#include <functional>

namespace nz {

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
            // for (T x : list): iterate the items of a List<T> as an array (no copy).
            const bool forEachSource = v->name.rfind("__nz_fe_arr_", 0) == 0 && v->initializer;
            if (forEachSource) {
                analyzeExpr(v->initializer.get());
                const Type ct = typeOf(v->initializer.get());
                if (ct.name == "List" && ct.typeArgs.size() == 1) {
                    const Token at = v->initializer->location;
                    v->initializer = std::make_unique<CallExpr>(at,
                        std::make_unique<MemberExpr>(at, std::move(v->initializer), "__items"),
                        std::vector<ExprPtr>{});
                }
            }
            if (v->type.kind == TypeKind::Unknown && v->initializer) {   // const/var x = expr;  (incl. array literals)
                Type inferred = typeOf(v->initializer.get());
                // Arrays are inferred too so that `for (T x : [a, b, c])` and `var xs = [1,2]` work.
                v->type = inferred;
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
            lowerMapLiteral(v->type, v->initializer);

            if (v->initializer) {
                if (!forEachSource) analyzeExpr(v->initializer.get());   // already done above (once only)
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
                    if (currentFunction_->name == "main")      // the top-level statements of main.nz
                        error(r->location, "The program (main.nz) cannot return a value: use exit(code) from nz.system "
                                           "to end it with an exit code");
                    else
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
            if (!t->catchBody && !t->finallyBody)
                error(t->location, "'try' needs a 'catch' or a 'finally' clause");
            analyzeStmt(t->body.get());
            if (t->catchBody) {
                symbols_.pushScope();
                if (t->catchType.kind == TypeKind::Unknown ||
                    (t->catchType.kind == TypeKind::Class && t->catchType.name.empty())) {
                    t->catchType = makeBuiltin(TypeKind::String);
                }
                // catch (SomeException e): an exception kind (class name). The variable holds the message
                // (a string); e.getMessage() returns it and e.getName() returns the kind.
                // `string`, an untyped catch and `Exception` catch everything.
                t->catchKind.clear();
                if (t->catchType.kind == TypeKind::Class && !symbols_.resolveType(t->catchType.name)) {
                    const std::string& kn = t->catchType.name;
                    static const char* const kBuiltinKinds[] = {
                        "Exception", "NullPointerException", "ArrayOutOfBoundsException", "DivisionByZeroException",
                        "ConstModificationException", "NumberFormatException", "NoSuchElementException",
                        "IOException", "FileException", "InputException", "ThreadException", "LockException"};
                    bool known = kn.size() > 9 && kn.compare(kn.size() - 9, 9, "Exception") == 0;
                    for (const char* b : kBuiltinKinds) if (kn == b) known = true;
                    if (known) {
                        t->catchKind = (kn == "Exception") ? "" : kn;
                        t->catchType = makeBuiltin(TypeKind::String);
                    }
                }
                checkTypeExists(t->catchType, t->location);
                Symbol catchSym(SymbolKind::Variable, t->catchName, t->catchType, t->location);
                catchSym.initialized = true;
                if (!symbols_.define(t->catchName, catchSym)) {
                    error(t->location, "Redeclaration of catch variable '" + t->catchName + "'");
                }
                analyzeStmt(t->catchBody.get());
                symbols_.popScope();
            }
            if (t->finallyBody) analyzeStmt(t->finallyBody.get());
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
        case StmtKind::GlobalInit:
            break;   // the variable and its initializer were analyzed as a top-level declaration
        default:
            break;
    }
}

// ------------------------------------------------------------
// Expressions
// ------------------------------------------------------------

} // namespace nz
