#include "Lexer.hpp"
#include "Parser.hpp"
#include "SemanticAnalyzer.hpp"
#include "Codegen.hpp"
#include <iostream>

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

    std::cout << "\n✅ Codegen test finished.\n";
    return 0;
}
