// Regression test: generic free functions and List/Map method signatures must
// produce matching LLVM FunctionType / call-site types (no TypeParam left as ptr
// while concrete i32/string values are passed).
#include "Lexer.hpp"
#include "Parser.hpp"
#include "SemanticAnalyzer.hpp"
#include "Codegen.hpp"
#include <iostream>
#include <string>

using namespace nz;

static bool run(const char* src, const char* name) {
    std::cout << "--- " << name << " ---\n";
    Lexer lexer(src);
    Parser parser(lexer);
    auto unit = parser.parseCompilationUnit(name);
    if (!unit) {
        std::cerr << "parse failed\n";
        return false;
    }
    SemanticAnalyzer sema;
    if (!sema.analyze(*unit)) {
        std::cerr << "semantic failed\n";
        return false;
    }
    Codegen cg("generics_test");
    if (!cg.generate(*unit)) {
        std::cerr << "codegen failed\n";
        return false;
    }
    // Verify the module (catches signature mismatches)
    std::string err;
    llvm::raw_string_ostream os(err);
    if (llvm::verifyModule(*cg.getModule(), &os)) {
        std::cerr << "LLVM verify failed:\n" << err << "\n";
        return false;
    }
    std::cout << "OK (module verified)\n";
    return true;
}

int main() {
    bool ok = true;

    // 1. Free generic function identity<T>
    ok &= run(R"(
T identity<T>(T value) => value;
void main() {
    int a = identity(42);
    string s = identity("NZ");
    write(a);
    write(s);
}
)", "identity.nz");

    // 2. List<int> method signatures must match T=int
    ok &= run(R"(
class List<T> {
    T[] data;
    List() { this.data = []; }
    void add(T x) { this.data.push(x); }
    int size() => this.data.length;
}
void main() {
    List<int> nums = List<int>();
    nums.add(10);
    nums.add(20);
    write(nums.size());
}
)", "list_int.nz");

    // 3. Map<string,int>
    ok &= run(R"(
class Map<K, V> {
    K[] keys;
    V[] values;
    Map() { this.keys = []; this.values = []; }
    void put(K key, V value) {
        this.keys.push(key);
        this.values.push(value);
    }
}
void main() {
    Map<string, int> ages = Map<string, int>();
    ages.put("Aina", 18);
}
)", "map_si.nz");

    if (ok) {
        std::cout << "\nAll generic codegen regression tests passed.\n";
        return 0;
    }
    std::cout << "\nSome tests failed.\n";
    return 1;
}
