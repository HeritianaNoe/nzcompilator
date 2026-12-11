// Regression: full monomorphization of generic class methods + nested generics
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

    ok &= run(R"(
T identity<T>(T value) => value;
void main() {
    int a = identity(42);
    string s = identity("NZ");
    write(a);
    write(s);
}
)", "identity.nz");

    // Specialization from a nested basic block must restore the caller's
    // exact IRBuilder insertion point (not merely the entry block).
    ok &= run(R"(
T identity<T>(T value) => value;
void main() {
    int before = 1;
    if (before == 1) {
        int inside = identity(9);
        write(inside);
    }
    int after = identity(10);
    write(after);
}
)", "identity_inside_branch.nz");

    ok &= run(R"(
class List<T> {
    T[] data;
    List() { this.data = []; }
    void add(T x) { this.data.push(x); }
    int size() => this.data.length;
    T get(int i) => this.data[i];
}
void main() {
    List<int> nums = List<int>();
    nums.add(10);
    nums.add(20);
    write(nums.size());
    write(nums.get(0));
}
)", "list_int.nz");

    ok &= run(R"(
class List<T> {
    T[] data;
    List() { this.data = []; }
    void add(T x) { this.data.push(x); }
    int size() => this.data.length;
}
void main() {
    List<string> names = List<string>();
    names.add("Aina");
    names.add("Heritiana");
    write(names.size());
}
)", "list_string.nz");

    ok &= run(R"(
class Map<K, V> {
    K[] keys;
    V[] values;
    Map() { this.keys = []; this.values = []; }
    void put(K key, V value) {
        this.keys.push(key);
        this.values.push(value);
    }
    int size() => this.keys.length;
}
void main() {
    Map<string, int> ages = Map<string, int>();
    ages.put("Aina", 18);
    ages.put("Noé", 22);
    write(ages.size());
}
)", "map_si.nz");

    // Generic function inference through a nested generic parameter.
    ok &= run(R"(
class List<T> {
    T[] data;
    List() { this.data = []; }
    void add(T value) { this.data.push(value); }
    T get(int index) => this.data[index];
}
T first<T>(List<T> values) => values.get(0);
void main() {
    List<string> names = List<string>();
    names.add("NZ");
    string result = first(names);
    write(result);
}
)", "generic_function_nested_parameter.nz");

    // Nested generics: List<List<int>>
    ok &= run(R"(
class List<T> {
    T[] data;
    List() { this.data = []; }
    void add(T x) { this.data.push(x); }
    int size() => this.data.length;
    T get(int i) => this.data[i];
}
void main() {
    List<List<int>> matrix = List<List<int>>();
    List<int> row = List<int>();
    row.add(1);
    row.add(2);
    matrix.add(row);
    write(matrix.size());
    write(matrix.get(0).size());
}
)", "list_list_int.nz");

    // T[] field uses array of substituted type
    ok &= run(R"(
class Box<T> {
    T[] items;
    Box() { this.items = []; }
    void push(T v) { this.items.push(v); }
    int len() => this.items.length;
}
void main() {
    Box<int> b = Box<int>();
    b.push(7);
    b.push(8);
    write(b.len());
}
)", "box_t_array.nz");

    if (ok) {
        std::cout << "\nAll generic / nested-generic codegen tests passed.\n";
        return 0;
    }
    std::cout << "\nSome tests failed.\n";
    return 1;
}
