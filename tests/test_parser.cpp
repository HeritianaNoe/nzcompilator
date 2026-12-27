#include "Lexer.hpp"
#include "Parser.hpp"
#include "AST.hpp"
#include <iostream>
#include <cassert>
#include <sstream>

using namespace nz;

// Very simple AST dumper for verification
void dumpExpr(const Expr* e, int indent = 0);
void dumpStmt(const Stmt* s, int indent = 0);
void dumpDecl(const Decl* d, int indent = 0);

std::string ind(int n) { return std::string(n * 2, ' '); }

void dumpExpr(const Expr* e, int indent) {
    if (!e) { std::cout << ind(indent) << "(null)\n"; return; }
    switch (e->kind) {
        case ExprKind::Literal: {
            auto* l = static_cast<const LiteralExpr*>(e);
            std::cout << ind(indent) << "Literal(" << l->value << ")";
            if (l->hasInterpolation) std::cout << " [interp]";
            std::cout << "\n";
            break;
        }
        case ExprKind::Ident: {
            auto* i = static_cast<const IdentExpr*>(e);
            std::cout << ind(indent) << "Ident(" << i->name << ")\n";
            break;
        }
        case ExprKind::This:
            std::cout << ind(indent) << "This\n";
            break;
        case ExprKind::Binary: {
            auto* b = static_cast<const BinaryExpr*>(e);
            std::cout << ind(indent) << "Binary(" << tokenTypeName(b->op) << ")\n";
            dumpExpr(b->left.get(), indent + 1);
            dumpExpr(b->right.get(), indent + 1);
            break;
        }
        case ExprKind::Unary: {
            auto* u = static_cast<const UnaryExpr*>(e);
            std::cout << ind(indent) << "Unary(" << tokenTypeName(u->op) << ")\n";
            dumpExpr(u->operand.get(), indent + 1);
            break;
        }
        case ExprKind::Assign: {
            auto* a = static_cast<const AssignExpr*>(e);
            std::cout << ind(indent) << "Assign\n";
            dumpExpr(a->target.get(), indent + 1);
            dumpExpr(a->value.get(), indent + 1);
            break;
        }
        case ExprKind::Call: {
            auto* c = static_cast<const CallExpr*>(e);
            std::cout << ind(indent) << "Call\n";
            dumpExpr(c->callee.get(), indent + 1);
            for (auto& arg : c->args) dumpExpr(arg.get(), indent + 1);
            break;
        }
        case ExprKind::Member: {
            auto* m = static_cast<const MemberExpr*>(e);
            std::cout << ind(indent) << "Member(." << m->member << ")\n";
            dumpExpr(m->object.get(), indent + 1);
            break;
        }
        case ExprKind::Index: {
            auto* i = static_cast<const IndexExpr*>(e);
            std::cout << ind(indent) << "Index\n";
            dumpExpr(i->object.get(), indent + 1);
            dumpExpr(i->index.get(), indent + 1);
            break;
        }
        case ExprKind::Construct: {
            auto* n = static_cast<const ConstructExpr*>(e);
            std::cout << ind(indent) << "New(" << n->typeName << ")\n";
            for (auto& a : n->args) dumpExpr(a.get(), indent + 1);
            break;
        }
        case ExprKind::Ternary: {
            auto* t = static_cast<const TernaryExpr*>(e);
            std::cout << ind(indent) << "Ternary\n";
            dumpExpr(t->cond.get(), indent + 1);
            dumpExpr(t->thenExpr.get(), indent + 1);
            dumpExpr(t->elseExpr.get(), indent + 1);
            break;
        }
        case ExprKind::ArrayLiteral: {
            auto* a = static_cast<const ArrayLiteralExpr*>(e);
            std::cout << ind(indent) << "ArrayLiteral[" << a->elements.size() << "]\n";
            for (auto& el : a->elements) dumpExpr(el.get(), indent + 1);
            break;
        }
        case ExprKind::MapLiteral: {
            auto* m = static_cast<const MapLiteralExpr*>(e);
            std::cout << ind(indent) << "MapLiteral{" << m->entries.size() << "}\n";
            break;
        }
        default:
            std::cout << ind(indent) << "Expr(kind=" << (int)e->kind << ")\n";
    }
}

void dumpStmt(const Stmt* s, int indent) {
    if (!s) { std::cout << ind(indent) << "(null stmt)\n"; return; }
    switch (s->kind) {
        case StmtKind::Block: {
            auto* b = static_cast<const BlockStmt*>(s);
            std::cout << ind(indent) << "Block{\n";
            for (auto& st : b->statements) dumpStmt(st.get(), indent + 1);
            std::cout << ind(indent) << "}\n";
            break;
        }
        case StmtKind::Expr: {
            auto* e = static_cast<const ExprStmt*>(s);
            std::cout << ind(indent) << "ExprStmt\n";
            dumpExpr(e->expr.get(), indent + 1);
            break;
        }
        case StmtKind::VarDecl: {
            auto* v = static_cast<const VarDeclStmt*>(s);
            std::cout << ind(indent) << "VarDecl(" << (v->isConst ? "const " : "")
                      << v->name << ")\n";
            if (v->initializer) dumpExpr(v->initializer.get(), indent + 1);
            break;
        }
        case StmtKind::If: {
            auto* i = static_cast<const IfStmt*>(s);
            std::cout << ind(indent) << "If\n";
            dumpExpr(i->condition.get(), indent + 1);
            dumpStmt(i->thenBranch.get(), indent + 1);
            if (i->elseBranch) dumpStmt(i->elseBranch.get(), indent + 1);
            break;
        }
        case StmtKind::While: {
            auto* w = static_cast<const WhileStmt*>(s);
            std::cout << ind(indent) << "While\n";
            dumpExpr(w->condition.get(), indent + 1);
            dumpStmt(w->body.get(), indent + 1);
            break;
        }
        case StmtKind::Return: {
            auto* r = static_cast<const ReturnStmt*>(s);
            std::cout << ind(indent) << "Return\n";
            if (r->value) dumpExpr(r->value.get(), indent + 1);
            break;
        }
        default:
            std::cout << ind(indent) << "Stmt(kind=" << (int)s->kind << ")\n";
    }
}

void dumpDecl(const Decl* d, int indent) {
    if (!d) return;
    switch (d->kind) {
        case DeclKind::Import: {
            auto* i = static_cast<const ImportDecl*>(d);
            std::cout << ind(indent) << "Import(\"" << i->path << "\")\n";
            break;
        }
        case DeclKind::Function:
        case DeclKind::Method: {
            auto* f = static_cast<const FunctionDecl*>(d);
            std::cout << ind(indent) << "Function(" << f->name
                      << (f->isStatic ? " static" : "")
                      << (f->isOverride ? " override" : "")
                      << ")\n";
            if (f->body) dumpStmt(f->body.get(), indent + 1);
            break;
        }
        case DeclKind::Class: {
            auto* c = static_cast<const ClassDecl*>(d);
            std::cout << ind(indent) << "Class(" << c->name
                      << (c->isAbstract ? " abstract" : "") << ")\n";
            if (!c->baseClass.empty())
                std::cout << ind(indent + 1) << "extends " << c->baseClass << "\n";
            for (auto& m : c->members) dumpDecl(m.get(), indent + 1);
            break;
        }
        case DeclKind::Constructor: {
            auto* ct = static_cast<const ConstructorDecl*>(d);
            std::cout << ind(indent) << "Constructor(" << ct->className << ")\n";
            if (ct->body) dumpStmt(ct->body.get(), indent + 1);
            break;
        }
        case DeclKind::Field: {
            auto* f = static_cast<const FieldDecl*>(d);
            std::cout << ind(indent) << "Field(" << f->name << ")\n";
            break;
        }
        case DeclKind::Interface: {
            auto* i = static_cast<const InterfaceDecl*>(d);
            std::cout << ind(indent) << "Interface(" << i->name << ")\n";
            break;
        }
        case DeclKind::Struct: {
            auto* s = static_cast<const StructDecl*>(d);
            std::cout << ind(indent) << "Struct(" << s->name << ")\n";
            break;
        }
        default:
            std::cout << ind(indent) << "Decl(kind=" << (int)d->kind << ")\n";
    }
}

int main() {
    const char* source = R"(
import "std.nz";

class Personne {
    string nom;
    int age = 20;

    Personne(string n, int a = 20) {
        this.nom = n;
        this.age = a;
    }

    string getNom() { return nom; }
    void setNom(string n) { nom = n; }
}

Personne p = Personne("Rakoto", 25);
write("Nom: {p.nom}, Age: {p.age}");
int[] t;
t = [];
t.add(10);
if (t.length() > 0) {
    write("ok");
}
for (int i = 0; i < 5; i = i + 1) {
    write("i");
}
)";

    std::cout << "=== Parsing sample .nz source ===\n\n";

    Lexer lexer(source);
    Parser parser(lexer);

    try {
        auto unit = parser.parseCompilationUnit("sample.nz");

        std::cout << "CompilationUnit with " << unit->declarations.size() << " top-level declarations:\n\n";
        for (auto& d : unit->declarations) {
            dumpDecl(d.get(), 0);
            std::cout << "\n";
        }

        // Assertions
        assert(unit->declarations.size() >= 3); // import + class + main

        bool hasImport = false, hasClass = false, hasMain = false;
        for (auto& d : unit->declarations) {
            if (d->kind == DeclKind::Import) hasImport = true;
            if (d->kind == DeclKind::Class) {
                hasClass = true;
                auto* cls = static_cast<const ClassDecl*>(d.get());
                assert(cls->name == "Personne");
                assert(!cls->members.empty());
            }
            if (d->kind == DeclKind::Function) {
                auto* fn = static_cast<const FunctionDecl*>(d.get());
                if (fn->name == "main") hasMain = true;
            }
        }
        assert(hasImport);
        assert(hasClass);
        assert(hasMain);

        // Native C ABI declarations preserve the foreign symbol and have no body.
        {
            Lexer ffiLx("extern int nexus_app_create_handle(); extern void nexus_window_show_handle(int window);");
            Parser ffiP(ffiLx);
            auto ffiUnit = ffiP.parseCompilationUnit("ffi.nz");
            assert(ffiUnit && ffiUnit->declarations.size() == 2);
            auto* createFn = static_cast<FunctionDecl*>(ffiUnit->declarations[0].get());
            auto* showFn = static_cast<FunctionDecl*>(ffiUnit->declarations[1].get());
            assert(createFn->isExtern && !createFn->body && createFn->name == "nexus_app_create_handle");
            assert(showFn->isExtern && !showFn->body && showFn->name == "nexus_window_show_handle");
            assert(showFn->params.size() == 1 && showFn->params[0].type.kind == TypeKind::Int);
        }

        // Arrays: `[]` is the empty array literal; `{}` is rejected
        {
            Lexer okLx("int[] a; a = []; int[] b = [1, 2];");
            Parser okP(okLx);
            assert(okP.parseCompilationUnit("ok.nz") != nullptr);

            Lexer badLx("int[] a = {};");
            Parser badP(badLx);
            assert(badP.parseCompilationUnit("bad.nz") == nullptr);
        }

        std::cout << "✅ Parser unit tests passed.\n";
        return 0;
    } catch (const ParseError& e) {
        std::cerr << "FAILED: " << e.what() << "\n";
        return 1;
    }
}
