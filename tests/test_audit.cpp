// Regression tests for bugs found during the audit (see CHANGELOG_AUDIT.md).
#include "Lexer.hpp"
#include "Parser.hpp"
#include "SemanticAnalyzer.hpp"
#include <iostream>
#include <string>

using namespace nz;

static int g_fail = 0;

// Returns the number of semantic errors whose message contains `needle`.
static int errorsMatching(const std::string& src, const std::string& needle) {
    Lexer lexer(src);
    Parser parser(lexer);
    auto unit = parser.parseCompilationUnit("audit.nz");
    if (!unit) { std::cerr << "parse failed: " << src << "\n"; ++g_fail; return -1; }
    SemanticAnalyzer sema;
    sema.analyze(*unit);
    int n = 0;
    for (const auto& e : sema.errors())
        if (e.message.find(needle) != std::string::npos) ++n;
    return n;
}

// true when the source does NOT parse (syntax / lexical error)
static bool parseFails(const std::string& src) {
    Lexer lexer(src);
    Parser parser(lexer);
    return parser.parseCompilationUnit("audit.nz") == nullptr;
}

static void expect(bool cond, const char* name) {
    std::cout << (cond ? "  ok   " : "  FAIL ") << name << "\n";
    if (!cond) ++g_fail;
}

int main() {
    std::cout << "=== audit regression tests ===\n";
    // A1: int is 64-bit; out-of-range literals must be rejected (used to wrap silently)
    expect(errorsMatching("int a = 99999999999999999999;", "out of range") == 1, "A1 decimal literal > int64 rejected");
    expect(errorsMatching("int a = 9223372036854775808;", "out of range") == 1, "A1 INT64_MAX + 1 rejected");
    expect(errorsMatching("int a = 9223372036854775807;", "out of range") == 0, "A1 INT64_MAX accepted");
    // hex keeps the full 64-bit pattern for bitwise code
    expect(errorsMatching("int a = 0xFFFFFFFFFFFFFFFF;", "out of range") == 0, "A1 64-bit hex accepted");
    expect(errorsMatching("int a = 0x1FFFFFFFFFFFFFFFF;", "out of range") == 1, "A1 65-bit hex rejected");
    // A2: assignment to const stays an error
    expect(errorsMatching("const int x = 5; x = 6;", "const") == 1, "A2 const assignment rejected");

    // A3: break is valid in a switch, but not at top level of a function.
    expect(errorsMatching("switch (1) { case 1: break; default: break; }", "break") == 0,
           "A3 break accepted inside switch");
    expect(errorsMatching("break;", "break") == 1,
           "A3 break rejected outside loop/switch");

    // B: diagnostics pass
    expect(errorsMatching("int a = \"1\";", "Type mismatch") == 1, "B1 int a = \"1\" rejected");
    expect(errorsMatching("int a = 1.5;", "Type mismatch") == 1, "B2 double -> int rejected");
    expect(errorsMatching("int cx = 5; int bx = cx;", "") == 0, "B3 cx / bx are identifiers");
    expect(errorsMatching("write();", "write()") == 1, "B4 write() without argument rejected");
    expect(errorsMatching("String s = \"a\";", "Unknown type") == 1, "B5 unknown type String");
    expect(errorsMatching("bool b = \"a\" - 1 > 0;", "Operator '-'") == 1, "B6 string - int rejected");

    expect(errorsMatching("int a = 0b1010 + 0o1234 + 0xfa21 + 0xFF;", "") == 0, "C1 0b/0o/0x literals accepted");
    expect(errorsMatching("int beach = 1; int ah = beach;", "") == 0, "C2 beach / ah stay identifiers");
    // D: lowercase prefix only, valid digits, no old suffix form
    expect(parseFails("int a = 0B1010;"), "D1 0B1010 rejected");
    expect(parseFails("int a = 0XFF;"), "D2 0XFF rejected");
    expect(parseFails("int a = 0O17;"), "D3 0O17 rejected");
    expect(parseFails("int a = 0b102;"), "D4 0b102 rejected");
    expect(parseFails("int a = 0o8;"), "D5 0o8 rejected");
    expect(parseFails("int a = 0x;"), "D6 0x rejected");
    expect(parseFails("int a = 0FFh;"), "D7 old suffix 0FFh rejected");
    expect(parseFails("int a = 1010b;"), "D8 old suffix 1010b rejected");
    // E: multi-dimensional arrays
    expect(errorsMatching("int[][] g = [[1, 2], [3]]; g.append([4]); g[0].append(5); g[0].remove(2); g[1].removeAt(0); int[] r = g[1]; g.removeAt(0); write(g[0][0]);", "") == 0, "E1 int[][] add/append/remove/removeAt");
    expect(errorsMatching("int[] a = [1, 2]; a.add(3);", "") == 0, "E2 array.add(value) is the way to add an element");
    expect(errorsMatching("int[] a = [1, 2]; a.push(3);", "no push") == 1, "E2b array.push() was removed");
    expect(errorsMatching("int[] a = [1, 2]; int x = a.pop();", "no pop") == 1, "E2c array.pop() was removed");
    expect(parseFails("struct P { int x; int get() { return x; } }"), "E6 a method in a struct is an error");
    expect(parseFails("struct P { int x; P(int v) { x = v; } }"), "E6b a constructor in a struct is an error");
    expect(errorsMatching("int a = null;", "never null") == 1, "E7 int cannot be null");
    expect(errorsMatching("double d = 1.5; bool b = d == null;", "never null") == 1, "E8 double == null is an error");
    expect(errorsMatching("bool b = null;", "never null") == 1, "E9 bool cannot be null");
    expect(errorsMatching("string s = null; write(s == null);", "") == 0, "E10 string can still be null");
    expect(errorsMatching("int f() { static int n; n = n + 1; return n; } write(f());", "") == 0, "E11 static local variable");
    expect(errorsMatching("int[][] g = [[1]]; g.add(5);", "Cannot add") == 1, "E3 push(int) on int[][] rejected");
    expect(errorsMatching("int[] a = [1]; a.shuffle();", "no member") == 1, "E4 unknown array method rejected");
    expect(errorsMatching("int[][] g = [[1]]; for (int[] r : g) { for (int v : r) { write(v); } }", "") == 0, "E5 nested for-each");
    expect(errorsMatching("string[][] g = [[1]];", "Type mismatch") == 1, "E6 int rows in string[][] rejected");

    // E7: expression-bodied function syntax is no longer part of NZ.
    expect(!parseFails("string name() => \"Square\";"), "E7 expression-bodied function accepted");
    expect(!parseFails("class Shape { string name() => \"Square\"; }"), "E8 expression-bodied method accepted");
    expect(parseFails("int f() => 1"), "E8b expression body needs a semicolon");

    // F: generic function type parameters must be scoped and preserved in signatures.
    expect(errorsMatching("T identity<T>(T value) { return value; } ", "") == 0,
           "F1 generic function parameter and return type resolve to T");
    expect(errorsMatching("T invalid<T>(int value) { return value; } ", "Return type mismatch") == 1,
           "F2 generic return type rejects an unrelated concrete type");
    expect(errorsMatching("T[] echo<T>(T[] values) { return values; } ", "") == 0,
           "F3 generic type parameter is preserved inside array types");
    expect(errorsMatching("class Box<T> { } Box<int> box = Box<int>();", "") == 0,
           "F4 generic variable declarations and constructor calls parse");
    expect(errorsMatching("T identity<T>(T value) { return value; } int use(int x) { return x; } ", "") == 0,
           "F5 generic type parameter does not leak into later declarations");

    // ---- Program = top-level statements of main.nz (there is no main()) ----
    {
        // a user-written main() is rejected with a helpful message
        expect(parseFails("void main() { write(1); }"), "M1 void main() is rejected");
        expect(parseFails("int main(string[] args) { return 0; }"), "M2 int main(string[] args) is rejected");

        // top-level statements are collected, in source order, into the internal entry function
        Lexer lx("int x = 1;\nwrite(x);\nint y = x + 1;\nwrite(y);\nint helper() { return 3; }");
        Parser ps(lx);
        auto unit = ps.parseCompilationUnit("main.nz");
        bool ok = unit != nullptr;
        FunctionDecl* entry = nullptr;
        if (ok)
            for (auto& d : unit->declarations)
                if (d->kind == DeclKind::Function && static_cast<FunctionDecl*>(d.get())->name == "main")
                    entry = static_cast<FunctionDecl*>(d.get());
        expect(ok && entry && entry->params.empty() && entry->returnType.kind == TypeKind::Void,
               "M3 top-level statements build a void entry function without parameters");
        // body = GlobalInit(x), write(x), GlobalInit(y), write(y)
        bool orderOk = false;
        if (entry && entry->body && entry->body->kind == StmtKind::Block) {
            auto& st = static_cast<BlockStmt*>(entry->body.get())->statements;
            orderOk = st.size() == 4 && st[0]->kind == StmtKind::GlobalInit && st[1]->kind == StmtKind::Expr &&
                      st[2]->kind == StmtKind::GlobalInit && st[3]->kind == StmtKind::Expr &&
                      static_cast<GlobalInitStmt*>(st[2].get())->var->initInPlace;
        }
        expect(orderOk, "M4 top-level variable initializers stay in source order with the statements");

        // a file with declarations only has no entry function (the driver reports "nothing to run")
        Lexer lx2("int twice(int a) { return a * 2; }\nclass A { }");
        Parser ps2(lx2);
        auto lib = ps2.parseCompilationUnit("lib.nz");
        bool hasEntry = false;
        if (lib) for (auto& d : lib->declarations)
            if (d->kind == DeclKind::Function && static_cast<FunctionDecl*>(d.get())->name == "main") hasEntry = true;
        expect(lib && !hasEntry, "M5 a file without top-level statements has no entry function");
        // initInPlace is only set when the file has statements
        Lexer lx3("int g = 5;\nint f() { return g; }");
        Parser ps3(lx3);
        auto lib3 = ps3.parseCompilationUnit("lib3.nz");
        bool hoisted = false;
        if (lib3) for (auto& d : lib3->declarations)
            if (d->kind == DeclKind::Global) hoisted = !static_cast<GlobalDecl*>(d.get())->var->initInPlace;
        expect(hoisted, "M6 variables of an imported/library file are initialized before the program");

        // statements of every kind at top level
        expect(errorsMatching("int[] a; a = []; a.add(1); for (int v : a) { write(v); } while (false) { } "
                              "try { throw \"x\"; } catch (string e) { write(e); } if (a.length() > 0) { write(1); } else { write(2); }", "") == 0,
               "M7 if / for / while / try / calls / assignments are valid at top level");
        expect(errorsMatching("write(1); return 3;", "cannot return a value") == 1, "M8 return <value> at top level is rejected");
        expect(errorsMatching("write(1); return;", "") == 0, "M9 plain return ends the program");
        expect(errorsMatching("int f(int n) { return n + 1; } write(f(1)); int f2(int n) { return n; }", "") == 0,
               "M10 functions are visible before and after the statements that use them");
        expect(parseFails("write(1) write(2);"), "M11 a top-level statement needs its ';'");
        expect(parseFails("else { write(1); }"), "M12 stray else at top level");
    }

    // X: exceptions - typed catch and finally
    {
        expect(errorsMatching("try { throw \"x\"; } finally { write(1); }", "") == 0,
               "X1 try / finally without catch is valid");
        expect(errorsMatching("try { write(1); } catch (DivisionByZeroException e) { write(e.getMessage()); } finally { write(2); }", "") == 0,
               "X2 catch (Kind e) + finally, e.getMessage() is a string");
        expect(errorsMatching("try { write(1); } catch (Exception e) { write(e.getName()); }", "") == 0,
               "X3 catch (Exception e) with e.getName()");
        expect(parseFails("try { write(1); }") || errorsMatching("try { write(1); }", "needs a 'catch' or a 'finally'") == 1,
               "X4 try needs a catch or a finally");
        expect(parseFails("finally { write(1); }"), "X5 stray finally is a syntax error");
        expect(errorsMatching("int f() { try { return 1; } finally { write(1); } }", "") == 0,
               "X6 try { return } finally { } counts as returning");
        expect(errorsMatching("try { write(1); } catch (Foo e) { write(1); }", "") >= 1,
               "X7 an unknown, non-exception type in catch is still an error");
    }

    if (g_fail) { std::cout << g_fail << " audit test(s) failed\n"; return 1; }
    std::cout << "audit tests passed\n";
    return 0;
}
