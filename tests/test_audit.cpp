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
    // A1: out-of-range decimal literals must be rejected (used to wrap silently)
    expect(errorsMatching("void main() { int a = 99999999999; }", "out of range") == 1, "A1 decimal literal > int32 rejected");
    expect(errorsMatching("void main() { int a = 2147483648; }", "out of range") == 1, "A1 2147483648 rejected");
    expect(errorsMatching("void main() { int a = 2147483647; }", "out of range") == 0, "A1 INT32_MAX accepted");
    // hex keeps the full 32-bit pattern for bitwise code
    expect(errorsMatching("void main() { int a = 0FFFFFFFFh; }", "out of range") == 0, "A1 0FFFFFFFFh accepted");
    expect(errorsMatching("void main() { int a = 0FFFFFFFFFh; }", "out of range") == 1, "A1 0FFFFFFFFFh rejected");
    // A2: assignment to const stays an error
    expect(errorsMatching("void main() { const int x = 5; x = 6; }", "const") == 1, "A2 const assignment rejected");

    // A3: break is valid in a switch, but not at top level of a function.
    expect(errorsMatching("void main() { switch (1) { case 1: break; default: break; } }", "break") == 0,
           "A3 break accepted inside switch");
    expect(errorsMatching("void main() { break; }", "break") == 1,
           "A3 break rejected outside loop/switch");

    // B: diagnostics pass
    expect(errorsMatching("void main() { int a = \"1\"; }", "Type mismatch") == 1, "B1 int a = \"1\" rejected");
    expect(errorsMatching("void main() { int a = 1.5; }", "Type mismatch") == 1, "B2 double -> int rejected");
    expect(errorsMatching("void main() { int cx = 5; int bx = cx; }", "") == 0, "B3 cx / bx are identifiers");
    expect(errorsMatching("void main() { write(); }", "write()") == 1, "B4 write() without argument rejected");
    expect(errorsMatching("void main() { String s = \"a\"; }", "Unknown type") == 1, "B5 unknown type String");
    expect(errorsMatching("void main() { bool b = \"a\" - 1 > 0; }", "Operator '-'") == 1, "B6 string - int rejected");

    expect(errorsMatching("void main() { int a = 1010b + 1234o + FA21h + 0FFh; }", "") == 0, "C1 b/o/h literals accepted");
    expect(errorsMatching("void main() { int beach = 1; int ah = beach; }", "") == 0, "C2 beach / ah stay identifiers");
    expect(errorsMatching("void main() { int a = 2; int Bx1 = a; }", "") == 0, "C3 Bx1 is an identifier now");

    // D: suffixes are lowercase only
    expect(parseFails("void main() { int a = 1010B; }"), "D1 1010B rejected");
    expect(parseFails("void main() { int a = FA21H; }"), "D2 FA21H rejected");
    expect(parseFails("void main() { int a = 1234O; }"), "D3 1234O rejected");
    // E: multi-dimensional arrays
    expect(errorsMatching("void main() { int[][] g = [[1, 2], [3]]; g.push([4]); g[0].push(5); int[] r = g.pop(); g.remove(0); write(g[0][0]); }", "") == 0, "E1 int[][] with push/pop/remove");
    expect(errorsMatching("void main() { int[][] g = [[1]]; g.push(5); }", "Cannot push") == 1, "E2 push(int) on int[][] rejected");
    expect(errorsMatching("void main() { int[] a = [1]; a.insert(1); }", "no member") == 1, "E3 unknown array method rejected");
    expect(errorsMatching("void main() { int[][] g = [[1]]; for (int[] r : g) { for (int v : r) { write(v); } } }", "") == 0, "E4 nested for-each");
    expect(errorsMatching("void main() { string[][] g = [[1]]; }", "Type mismatch") == 1, "E5 int rows in string[][] rejected");

    // F: generic function type parameters must be scoped and preserved in signatures.
    expect(errorsMatching("T identity<T>(T value) => value; void main() { }", "") == 0,
           "F1 generic function parameter and return type resolve to T");
    expect(errorsMatching("T invalid<T>(int value) => value; void main() { }", "Return type mismatch") == 1,
           "F2 generic return type rejects an unrelated concrete type");
    expect(errorsMatching("T[] echo<T>(T[] values) => values; void main() { }", "") == 0,
           "F3 generic type parameter is preserved inside array types");
    expect(errorsMatching("class Box<T> { } void main() { Box<int> box = Box<int>(); }", "") == 0,
           "F4 generic variable declarations and constructor calls parse");
    expect(errorsMatching("T identity<T>(T value) => value; int use(int x) => x; void main() { }", "") == 0,
           "F5 generic type parameter does not leak into later declarations");

    if (g_fail) { std::cout << g_fail << " audit test(s) failed\n"; return 1; }
    std::cout << "audit tests passed\n";
    return 0;
}
