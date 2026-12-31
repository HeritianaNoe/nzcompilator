#include "Lexer.hpp"
#include "Parser.hpp"
#include "SemanticAnalyzer.hpp"
#include <iostream>
#include <string>
#include <vector>

// nz.system: Thread, Lock and Future<T> are only known when `import nz.system;` is present.
using namespace nz;
static int g_failures = 0;

static std::vector<std::string> errorsOf(const std::string& src, bool systemImported) {
    Lexer lexer(src);
    Parser parser(lexer);
    auto unit = parser.parseCompilationUnit("case.nz");
    std::vector<std::string> out;
    if (!unit || parser.errorCount() != 0) { out.push_back("<does not parse>"); return out; }
    unit->systemImported = systemImported;
    SemanticAnalyzer sema;
    sema.analyze(*unit);
    for (const auto& e : sema.errors())
        if (e.message.find("[note]") == std::string::npos) out.push_back(e.message);
    return out;
}

static void expectOk(const char* name, const std::string& src, bool imported = true) {
    auto e = errorsOf(src, imported);
    if (!e.empty()) { std::cout << "  FAIL " << name << ": unexpected error: " << e[0] << "\n"; ++g_failures; }
    else std::cout << "  ok   " << name << "\n";
}

static void expectError(const char* name, const std::string& src, const std::string& frag, bool imported = true) {
    for (const auto& m : errorsOf(src, imported))
        if (m.find(frag) != std::string::npos) { std::cout << "  ok   " << name << "\n"; return; }
    std::cout << "  FAIL " << name << ": expected an error containing \"" << frag << "\"\n";
    ++g_failures;
}

int main() {
    std::cout << "=== nz.system: Thread / Lock / Future / ThreadPool ===\n";
    const std::string fut = "int sq(int n) { return n * n; }\nvoid job(int n) { }\n";

    expectOk("Future<int> with get()", fut + "Future<int> f = Future<int>(sq, 5); int r = f.get(); bool d = f.isDone();");
    expectOk("Thread and Lock with the import", fut + "Lock l = Lock();\nThread t = Thread(job, 1); t.start(); t.wait(); l.lock(); l.unlock();");
    expectError("Thread needs the import", fut + "Thread t = Thread(job, 1);", "import nz.system", false);
    expectError("Lock needs the import", "Lock l = Lock();\n", "import nz.system", false);
    expectError("Future needs the import", fut + "Future<int> f = Future<int>(sq, 5);", "import nz.system", false);
    expectError("Future function must return a value", fut + "Future<int> f = Future<int>(job, 1);", "returns nothing");
    expectError("Future type argument must match", fut + "Future<string> f = Future<string>(sq, 1);", "returns int but the Future is declared as Future<string>");
    expectError("Future argument count", fut + "Future<int> f = Future<int>(sq);", "Missing argument 1");
    expectError("Future needs a function name", "Future<int> f = Future<int>(5);", "top-level function");
    expectError("get() has the type argument as type", fut + "Future<int> f = Future<int>(sq, 2); string s = f.get();", "string");
    expectOk("ThreadPool submit and lifecycle", fut + "ThreadPool p = ThreadPool(2); p.submit(job, 1); int n = p.size(); p.wait(); p.shutdown();");
    expectError("ThreadPool needs the import", fut + "ThreadPool p = ThreadPool(2);", "import nz.system", false);
    expectError("ThreadPool task must return void",
                fut + "ThreadPool p = ThreadPool(2); p.submit(sq, 1);", "task must return void");
    expectError("ThreadPool task argument count",
                fut + "ThreadPool p = ThreadPool(2); p.submit(job);", "wrong number of arguments for ThreadPool task");
    expectError("ThreadPool submit requires a function name",
                fut + "ThreadPool p = ThreadPool(2); p.submit(5);", "top-level function name first");

    std::cout << (g_failures == 0 ? "\n✅ nz.system tests passed.\n" : "\n❌ nz.system tests FAILED.\n");
    return g_failures == 0 ? 0 : 1;
}
