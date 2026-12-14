#include "Lexer.hpp"
#include "Parser.hpp"
#include "SemanticAnalyzer.hpp"
#include "Codegen.hpp"
#include <fstream>
#include <iostream>
#include <sstream>

using namespace nz;

int main() {
    const char* source = R"(
void main() {
    int x = 10;
    int y = 20;
    int z = x + y;
    write(z);
    if (z > 25) {
        write("big");
    } else {
        write("small");
    }
    int[] t;
    t = [];
    t.push(42);
    write(t.length);
    write("Hello from .nz");

    // Regression: break inside a switch nested in a loop must leave the switch,
    // not the surrounding loop. Codegen must also stop emitting after the branch.
    int i = 0;
    while (i < 3) {
        switch (i) {
            case 1:
                break;
            default:
                write(i);
        }
        i++;
    }

    switch (2) {
        case 2:
            break;
        default:
            write("default");
    }
}
)";

    std::cout << "=== Codegen + Runtime test ===\n\n";

    Lexer lexer(source);
    Parser parser(lexer);
    auto unit = parser.parseCompilationUnit("sample.nz");
    if (!unit) {
        std::cerr << "Parse failed\n";
        return 1;
    }

    SemanticAnalyzer sema;
    sema.analyze(*unit);

    Codegen cg("nz_test");
    if (!cg.generate(*unit)) {
        std::cerr << "Codegen failed\n";
        return 1;
    }

    std::cout << "--- Generated LLVM IR (excerpt) ---\n";
    cg.dump();

    if (cg.emitIR("sample.ll")) {
        std::cout << "\nIR written to sample.ll\n";
    }

    // Regression: a string's built-in isEmpty() must not be dispatched virtually just
    // because an unrelated class declares a method named isEmpty().
    {
        const char* src2 = R"(
class Box {
    string raw;
    Box(string r) { this.raw = r; }
    bool isEmpty() { return this.raw.isEmpty(); }
}
void main() {
    string s = "OK";
    write(s.isEmpty());
}
)";
        Lexer lx2(src2);
        Parser ps2(lx2);
        auto u2 = ps2.parseCompilationUnit("strempty.nz");
        if (!u2) { std::cerr << "Parse failed (isEmpty regression)\n"; return 1; }
        SemanticAnalyzer sa2;
        sa2.analyze(*u2);
        Codegen cg2("nz_test_strempty");
        if (!cg2.generate(*u2) || !cg2.emitIR("strempty.ll")) {
            std::cerr << "Codegen failed (isEmpty regression)\n";
            return 1;
        }
        std::ifstream f("strempty.ll");
        std::stringstream ss;
        ss << f.rdbuf();
        const std::string ir = ss.str();
        const size_t mainPos = ir.find("define i32 @main");
        const std::string mainBody = mainPos == std::string::npos ? "" : ir.substr(mainPos);
        if (mainBody.find("nz_str_is_empty") == std::string::npos) {
            std::cerr << "string.isEmpty() was not lowered to nz_str_is_empty\n";
            return 1;
        }
    }

    std::cout << "\n✅ Codegen test finished.\n";
    return 0;
}
