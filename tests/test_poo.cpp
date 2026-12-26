#include "Lexer.hpp"
#include "Parser.hpp"
#include "SemanticAnalyzer.hpp"
#include <iostream>
#include <cassert>
#include <vector>
#include <memory>

using namespace nz;

// ---------------------------------------------------------------------------
// Java-like class / interface rules (override signatures, inherited members,
// abstract methods, abstract instantiation, interface inheritance, visibility).
// Every case is a tiny .nz program.
// ---------------------------------------------------------------------------
static int g_failures = 0;

static std::vector<std::string> analyzeErrors(const std::string& src, bool* parsed = nullptr) {
    std::vector<std::string> out;
    Lexer lexer(src);
    Parser parser(lexer);
    auto unit = parser.parseCompilationUnit("case.nz");
    if (parsed) *parsed = unit && parser.errorCount() == 0;
    if (!unit) return out;
    SemanticAnalyzer sema;
    sema.analyze(*unit);
    for (const auto& e : sema.errors()) {
        if (e.message.find("[note]") == std::string::npos) {
            out.push_back(e.message);
        }
    }
    return out;
}

static void expectOk(const char* name, const std::string& src) {
    bool parsed = false;
    auto errs = analyzeErrors(src, &parsed);
    if (!parsed) {
        std::cout << "  FAIL " << name << ": test source does not parse\n";
        ++g_failures;
        return;
    }
    if (!errs.empty()) {
        std::cout << "  FAIL " << name << ": unexpected error: " << errs[0] << "\n";
        ++g_failures;
        return;
    }
    std::cout << "  ok   " << name << "\n";
}

static void expectError(const char* name, const std::string& src, const std::string& fragment) {
    bool parsed = false;
    auto errs = analyzeErrors(src, &parsed);
    if (!parsed) {
        std::cout << "  FAIL " << name << ": test source does not parse\n";
        ++g_failures;
        return;
    }
    for (const auto& e : errs) {
        if (e.find(fragment) != std::string::npos) {
            std::cout << "  ok   " << name << "\n";
            return;
        }
    }
    std::cout << "  FAIL " << name << ": expected an error containing \"" << fragment << "\", got "
              << (errs.empty() ? std::string("none") : "\"" + errs[0] + "\"") << "\n";
    ++g_failures;
}

static int runOopTests() {
    std::cout << "\n=== Java-like class/interface rules ===\n";
    const std::string shape = "interface Shape { double area(); string name(); }\n";

    // 1. override / implementation signature
    expectError("return type of override must match the interface (string vs double)", shape + R"(
abstract class Figure implements Shape {
    string area() { return "x"; }
    string name() { return "f"; }
}
)", "returns string but interface Shape declares it as double");

    expectError("return type is checked on an implementation", shape + R"(
abstract class Figure implements Shape {
    string area() { return "x"; }
    string name() { return "f"; }
}
)", "returns string but interface Shape declares it as double");

    expectError("override with other parameter types is not an override", R"(
class Base { void put(int v) { } }
class Sub extends Base { override void put(string v) { } }
)", "does not override any method");

    expectError("override of a method that does not exist", R"(
class Base { void put(int v) { } }
class Sub extends Base { override void remove(int v) { } }
)", "No matching method 'remove'");

    expectError("override return type mismatch against a base class", R"(
class Base { int size() { return 1; } }
class Sub extends Base { override string size() { return "1"; } }
)", "returns string but class Base declares it as int");

    // 'override' is only for methods that have a body
    const std::string onlyBody = "'override' is not allowed";
    expectError("override on an interface implementation is rejected", shape + R"(
class Square implements Shape {
    override double area() { return 1.0; }
    string name() { return "s"; }
}
)", onlyBody);
    expectError("override on an abstract method implementation is rejected", R"(
abstract class Member { string role(); }
class Student extends Member { override string role() { return "e"; } }
)", onlyBody);
    expectError("override on an abstract declaration is rejected", R"(
class Member { string role() { return "d"; } }
abstract class Staff extends Member { override string role(); }
)", onlyBody);
    expectOk("override of a concrete method", R"(
class Member { string role() { return "Developer"; } }
class Student extends Member { override string role() { return "Etudiant"; } }
)");
    expectOk("override of a concrete method that implemented an abstract one", R"(
abstract class A { string role(); }
class B extends A { string role() { return "b"; } }
class C extends B { override string role() { return "c"; } }
)");

    expectError("missing override on a concrete method", R"(
class Member { string role() { return "d"; } }
class Student extends Member { string role() { return "e"; } }
)", "Missing 'override'");
    expectError("missing override two levels up", R"(
class A { void f() { } }
class B extends A { }
class C extends B { void f() { } }
)", "Missing 'override'");
    expectOk("overload does not need override", R"(
class A { void f(int v) { } }
class B extends A { void f(string v) { } }
)");

    expectOk("valid implementation", shape + R"(
class Square implements Shape {
    double s;
    Square(double s) { this.s = s; }
    double area() { return this.s * this.s; }
    string name() { return "square"; }
}
)");

    expectOk("covariant return type (subclass) is accepted", R"(
class Animal { }
class Dog extends Animal { }
class Shelter { Animal adopt() { return Animal(); } }
class DogShelter extends Shelter { override Dog adopt() { return Dog(); } }
)");

    expectOk("interface type parameter acts as a wildcard", R"(
interface Box<T> { T get(); void set(T v); }
class IntBox implements Box {
    int v;
    int get() { return this.v; }
    void set(int x) { this.v = x; }
}
)");

    // 2. interface implemented through an inherited method
    expectOk("interface method implemented by the base class", shape + R"(
class Base {
    double area() { return 1.0; }
    string name() { return "base"; }
}
class Sub extends Base implements Shape { }
)");

    expectError("interface method missing everywhere", shape + R"(
class Broken implements Shape {
    double area() { return 1.0; }
}
)", "does not implement interface method 'string name()'");

    expectError("interface method with other parameter types is not implemented", R"(
interface Sink { void put(int v); }
class Bad implements Sink { void put(string v) { } }
)", "does not implement interface method 'void put(int v)'");

    // 3. abstract methods inherited by concrete classes
    expectError("concrete class must implement inherited abstract method", R"(
abstract class Figure { double perimeter(); }
class Rect extends Figure { }
)", "must implement abstract method 'double perimeter()' inherited from 'Figure'");

    expectOk("concrete class implements the inherited abstract method", R"(
abstract class Figure { double perimeter(); }
class Rect extends Figure { double perimeter() { return 4.0; } }
)");

    expectOk("abstract subclass may keep abstract methods", R"(
abstract class Figure { double perimeter(); }
abstract class Round extends Figure { }
)");

    expectError("abstract method two levels up is still required", R"(
abstract class Figure { double perimeter(); }
abstract class Round extends Figure { }
class Circle extends Round { }
)", "must implement abstract method 'double perimeter()'");

    expectError("interface method left over by an abstract base is required", shape + R"(
abstract class Figure implements Shape { double area() { return 0.0; } }
class Rect extends Figure { }
)", "does not implement interface method 'string name()'");

    expectOk("grand-parent implementation satisfies the requirement", shape + R"(
abstract class Figure implements Shape {
    double area() { return 30.0; }
    string name() { return "figure"; }
}
class Rect extends Figure { }
)");

    // 4. abstract classes cannot be instantiated
    expectError("abstract class cannot be instantiated", R"(
abstract class Animal { void speak(); }
Animal a = Animal();
)", "Cannot instantiate abstract class 'Animal'");

    expectOk("concrete subclass can be instantiated and upcast", R"(
abstract class Animal { void speak(); }
class Dog extends Animal { void speak() { write("woof"); } }
Animal a = Dog(); a.speak();
)");

    expectOk("parent constructor call is not an instantiation", R"(
abstract class Figure {
    protected string label;
    Figure(string label) { this.label = label; }
    double perimeter();
}
class Rect extends Figure {
    Rect() { Figure("rect"); }
    double perimeter() { return 4.0; }
}
Rect r = Rect();
)");

    // 5. interface A extends B, C
    const std::string chain = "interface A { void a(); }\ninterface B extends A { void b(); }\n";

    expectOk("class implements a sub-interface and all its parents", chain + R"(
class C implements B { void a() { } void b() { } }
)");

    expectError("methods of the parent interface are required too", chain + R"(
class C implements B { void b() { } }
)", "does not implement interface method 'void a()' required by interface 'A'");

    expectOk("an object is usable through the parent and the sub-interface", chain + R"(
class C implements B { void a() { } void b() { } }
C c = C(); B y = c; A x = c; y.a(); y.b(); x.a();
)");

    expectError("a parent interface variable cannot call a sub-interface method", chain + R"(
class C implements B { void a() { } void b() { } }
A x = C(); x.b();
)", "no member 'b'");

    expectError("a class implementing only the parent is not a sub-interface value", chain + R"(
class OnlyA implements A { void a() { } }
B y = OnlyA();
)", "OnlyA");

    expectOk("an interface can extend several interfaces (diamond is fine)", R"(
interface A { void a(); }
interface L extends A { void l(); }
interface R extends A { void r(); }
interface D extends L, R { void d(); }
class X implements D { void a() { } void l() { } void r() { } void d() { } }
)");

    expectError("extending an unknown interface", R"(
interface B extends Nope { void b(); }
)", "Interface 'Nope' not found");

    expectError("an interface cannot extend a class", R"(
class K { }
interface B extends K { void b(); }
)", "'K' is not an interface");

    expectError("cyclic interface inheritance", R"(
interface P extends Q { void p(); }
interface Q extends P { void q(); }
)", "Cyclic interface inheritance");

    expectError("an interface cannot extend itself", R"(
interface P extends P { void p(); }
)", "Cyclic interface inheritance");

    expectError("a sub-interface cannot change the return type of a parent method", R"(
interface A { int size(); }
interface B extends A { string size(); }
)", "returns string but interface A declares it as int");

    // 6. private / protected / public visibility
    const std::string acct = R"(
class Acct {
    private double bal;
    protected int pin;
    public string owner;
    string label;
    private void audit() { }
    protected void log() { }
    public double balance() { return this.bal; }
    public void touch(Acct other) { other.bal = 1.0; this.audit(); }
}
)";

    expectError("private field is not reachable from outside", acct + R"(
Acct a = Acct(); a.bal = 1.0;
)", "'bal' has private access in 'Acct'");

    expectError("private method is not reachable from outside", acct + R"(
Acct a = Acct(); a.audit();
)", "'audit' has private access in 'Acct'");

    expectError("protected field is not reachable from outside", acct + R"(
Acct a = Acct(); int x = a.pin;
)", "'pin' has protected access in 'Acct'");

    expectError("protected method is not reachable from outside", acct + R"(
Acct a = Acct(); a.log();
)", "'log' has protected access in 'Acct'");

    expectError("unmarked field defaults to protected and is not reachable from outside", acct + R"(
Acct a = Acct(); a.label = "y";
)", "'label' has protected access in 'Acct'");

    expectOk("public and own-class access are allowed", acct + R"(
Acct a = Acct(); a.owner = "x"; write("{a.balance()}"); a.touch(a);
)");

    expectOk("a subclass may use protected and unmarked members", acct + R"(
class Sav extends Acct {
    void bump() { this.pin = 1; this.label = "ok"; this.log(); log(); pin = 2; }
}
)");

    expectError("a subclass cannot use a private member (this.x)", acct + R"(
class Sav extends Acct { void bump() { this.bal = 1.0; } }
)", "'bal' has private access in 'Acct'");

    expectError("a subclass cannot use a private member (unqualified)", acct + R"(
class Sav extends Acct { void bump() { bal = 1.0; } }
)", "'bal' has private access in 'Acct'");

    expectError("a subclass cannot call a private method", acct + R"(
class Sav extends Acct { void bump() { audit(); } }
)", "'audit' has private access in 'Acct'");

    expectOk("a local variable may reuse the name of an inherited private field", acct + R"(
class Sav extends Acct { void bump() { double bal = 2.0; write("{bal}"); } }
)");

    expectError("another class cannot reach a protected member of an unrelated class", acct + R"(
class Spy { void peek(Acct a) { a.pin = 3; } }
)", "'pin' has protected access in 'Acct'");

    expectError("private constructor cannot be called from outside", R"(
class One { private One() { } static One make() { return One(); } }
One o = One();
)", "Constructor of 'One' has private access in 'One'");

    expectOk("private constructor is usable inside its class", R"(
class One { private One() { } static One make() { return One(); } }
One o = One.make();
)");

    expectOk("protected constructor can be chained from a subclass", R"(
class Base { protected Base(int x) { } }
class Sub extends Base { Sub() { Base(1); } }
)");

    expectError("protected constructor cannot be called from outside", R"(
class Base { protected Base(int x) { } }
Base b = Base(1);
)", "Constructor of 'Base' has protected access in 'Base'");

    std::cout << (g_failures == 0 ? "\n✅ OOP rule tests passed.\n" : "\n❌ OOP rule tests FAILED.\n");
    
    // --- Inheritance style from language docs (Animal / Chien) ---
    expectOk("Animal/Chien extends + override + parent ctor", R"(
class Animal {
    protected string nom;
    Animal(string nom) { this.nom = nom; }
    void manger() { }
}
class Chien extends Animal {
    private string race;
    Chien(string nom, string race) {
        Animal(nom);
        this.race = race;
    }
    public override void manger() { }
    public void aboyer() { }
}
Chien c = Chien("Rex", "Berger");
c.manger();
c.aboyer();
Animal a = c;
a.manger();
)");

    expectOk("optional new before constructor", R"(
class Box { int n; Box(int n) { this.n = n; } }
Box b = new Box(1);
)");

    expectOk("struct positional construction Point(3, 6)", R"(
struct Point { int x; int y; }
Point p = Point(3, 6);
)");

    expectOk("struct default construction Point()", R"(
struct Point { int x = 0; int y = 0; }
Point p = Point();
)");

    expectError("struct wrong arity", R"(
struct Point { int x; int y; }
Point p = Point(1);
)", "expects 2");

    expectOk("var local type inference", R"(
var message = "Bonjour";
var nombre = 42;
nombre = nombre + 1;
)");

    expectError("const variable is not assignable", R"(
const int max = 100;
max = 200;
)", "Cannot assign to const variable");

    expectError("const inferred is not assignable", R"(
const message = "hi";
message = "bye";
)", "Cannot assign to const variable");

    expectOk("for-each over array literal", R"(
for (string f : ["vary", "tsaramaso", "saosisy"]) {
    // ok
}
)");

    expectOk("for-each over named array", R"(
string[] fruits = ["vary", "tsaramaso"];
for (string f : fruits) { }
)");

    expectOk("var is assignable after inference", R"(
var n = 1;
n = 2;
n = n + 3;
)");

return g_failures;
}

int main() {
    const char* source = R"(
// write() is a language builtin — no import required for this sample
interface Printable {
    void print();
}

class Personne {
    public string nom;
    public int age = 20;
    public static int count = 0;

    Personne(string n, int a = 20) {
        this.nom = n;
        this.age = a;
    }

    public string getNom() { return nom; }
    public void setNom(string n) {
        nom = n;
    }

    public void print() {
        write(nom);
    }
}

class Etudiant extends Personne implements Printable {
    public int niveau;

    Etudiant(string n, int a, int niv) {
        Personne(n, a);
        this.niveau = niv;
    }

    public override void print() {
        write("etudiant");
    }
}

Personne p = Personne("Rakoto", 25);
const int x = 10;
int[] t;
t = [];
t.add(10);
if (t.length() > 0) {
    write("ok");
}
write("Nom: {p.nom}");
)";

    std::cout << "=== Semantic analysis of sample .nz ===\n\n";

    Lexer lexer(source);
    Parser parser(lexer);
    auto unit = parser.parseCompilationUnit("sample.nz");

    if (!unit) {
        std::cerr << "Parse failed\n";
        return 1;
    }

    SemanticAnalyzer sema;
    bool ok = sema.analyze(*unit);

    std::cout << "Errors found: " << sema.errors().size() << "\n";
    for (const auto& e : sema.errors()) {
        std::cout << "  " << e.toString() << "\n";
    }
    for (const auto& w : sema.warnings()) {
        std::cout << "  " << w.toString() << "\n";
    }

    bool hasHardError = !sema.errors().empty();
    for (const auto& e : sema.errors()) {
        std::cout << "Hard error: " << e.message << "\n";
    }

    // notes/warnings must not fail analyze(); only real errors do
    assert(ok && !hasHardError && "Sample .nz should pass semantic analysis without hard errors");
    assert(unit->declarations.size() >= 3);

    auto* personne = sema.symbols().resolveType("Personne");
    assert(personne != nullptr && "Personne type should be registered");
    assert(personne->kind == SymbolKind::Class);

    auto* printable = sema.symbols().resolveType("Printable");
    assert(printable != nullptr && "Printable interface should be registered");

    auto* etudiant = sema.symbols().resolveType("Etudiant");
    assert(etudiant != nullptr);

    std::cout << "\nRegistered types:\n";
    std::cout << "  Personne  → " << (personne ? "OK" : "MISSING") << "\n";
    std::cout << "  Printable → " << (printable ? "OK" : "MISSING") << "\n";
    std::cout << "  Etudiant  → " << (etudiant ? "OK" : "MISSING") << "\n";

    std::cout << "\n✅ Semantic analyzer unit tests passed (no hard errors).\n";

    return runOopTests() == 0 ? 0 : 1;
}