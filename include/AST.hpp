#pragma once
#include "Token.hpp"
#include <memory>
#include <string>
#include <vector>
#include <optional>
#include <variant>

namespace nz {

// Forward declarations
struct Expr;
struct Stmt;
struct Decl;

using ExprPtr  = std::unique_ptr<Expr>;
using StmtPtr  = std::unique_ptr<Stmt>;
using DeclPtr  = std::unique_ptr<Decl>;

// ------------------------------------------------------------
// Types (simple for now – will be refined in semantic analysis)
// ------------------------------------------------------------
enum class TypeKind {
    // int: only integer type. Holds values in the signed 32-bit range by default
    // and up to signed 64-bit; literals outside that range are an error.
    Int, Bool, Double, String, Void, Null,
    Array,          // e.g. int[]
    Class, Struct, Interface, Enum,
    Map,            // anonymous map / dictionary
    TypeParam,      // T, K, V inside generic scope
    Generic,        // List<int>, Map<string,int>  (name + typeArgs)
    Unknown
};

struct Type {
    TypeKind kind = TypeKind::Unknown;
    std::string name;               // class/struct/interface name or type-param name
    std::shared_ptr<Type> element;  // for arrays
    std::vector<Type> typeArgs;     // for Generic: List<int> → name=List, typeArgs=[int]
                                    // also used on Class types that are instantiations

    Type() = default;
    explicit Type(TypeKind k) : kind(k) {}
    Type(TypeKind k, std::string n) : kind(k), name(std::move(n)) {}

    // Convenience: is this a generic instantiation?
    bool isGenericInst() const {
        return (kind == TypeKind::Generic || kind == TypeKind::Class) && !typeArgs.empty();
    }
};

// ------------------------------------------------------------
// Expressions
// ------------------------------------------------------------
enum class ExprKind {
    Literal, Ident, This,
    Unary, Binary, Assign, Ternary,
    Call, Member, Index, Construct,
    ArrayLiteral, MapLiteral, Lambda
};

struct Expr {
    ExprKind kind;
    Token location;                 // primary token for diagnostics

    explicit Expr(ExprKind k, Token loc) : kind(k), location(std::move(loc)) {}
    virtual ~Expr() = default;
};

struct LiteralExpr : Expr {
    enum class LitKind { Int, Double, Bool, String, Null };
    LitKind litKind;
    std::string value;              // raw text
    bool hasInterpolation = false;  // only for strings
    // One entry per {expression} of a string literal (null: not an expression, kept as text).
    std::vector<std::unique_ptr<Expr>> interpolated;
    bool interpolationParsed = false;

    LiteralExpr(Token loc, LitKind k, std::string val, bool interp = false)
        : Expr(ExprKind::Literal, std::move(loc)), litKind(k), value(std::move(val)), hasInterpolation(interp) {}
};

struct IdentExpr : Expr {
    std::string name;
    IdentExpr(Token loc, std::string n)
        : Expr(ExprKind::Ident, std::move(loc)), name(std::move(n)) {}
};

struct ThisExpr : Expr {
    explicit ThisExpr(Token loc) : Expr(ExprKind::This, std::move(loc)) {}
};

struct UnaryExpr : Expr {
    TokenType op;
    ExprPtr operand;
    bool postfix = false;           // i++ / i-- (value = old value)
    UnaryExpr(Token loc, TokenType o, ExprPtr e)
        : Expr(ExprKind::Unary, std::move(loc)), op(o), operand(std::move(e)) {}
};

struct BinaryExpr : Expr {
    TokenType op;
    ExprPtr left, right;
    BinaryExpr(Token loc, TokenType o, ExprPtr l, ExprPtr r)
        : Expr(ExprKind::Binary, std::move(loc)), op(o), left(std::move(l)), right(std::move(r)) {}
};

struct AssignExpr : Expr {
    ExprPtr target;                 // Ident / Member / Index
    ExprPtr value;
    AssignExpr(Token loc, ExprPtr t, ExprPtr v)
        : Expr(ExprKind::Assign, std::move(loc)), target(std::move(t)), value(std::move(v)) {}
};

struct TernaryExpr : Expr {
    ExprPtr cond, thenExpr, elseExpr;
    TernaryExpr(Token loc, ExprPtr c, ExprPtr t, ExprPtr e)
        : Expr(ExprKind::Ternary, std::move(loc)), cond(std::move(c)), thenExpr(std::move(t)), elseExpr(std::move(e)) {}
};

struct CallExpr : Expr {
    ExprPtr callee;
    std::vector<ExprPtr> args;
    CallExpr(Token loc, ExprPtr c, std::vector<ExprPtr> a)
        : Expr(ExprKind::Call, std::move(loc)), callee(std::move(c)), args(std::move(a)) {}
};

struct MemberExpr : Expr {
    ExprPtr object;
    std::string member;
    MemberExpr(Token loc, ExprPtr obj, std::string m)
        : Expr(ExprKind::Member, std::move(loc)), object(std::move(obj)), member(std::move(m)) {}
};

struct IndexExpr : Expr {
    ExprPtr object;
    ExprPtr index;
    IndexExpr(Token loc, ExprPtr obj, ExprPtr idx)
        : Expr(ExprKind::Index, std::move(loc)), object(std::move(obj)), index(std::move(idx)) {}
};

struct ConstructExpr : Expr {
    std::string typeName;
    std::vector<Type> typeArgs;     // List<int>() → typeArgs = [int]
    std::vector<ExprPtr> args;
    ConstructExpr(Token loc, std::string name, std::vector<ExprPtr> a)
        : Expr(ExprKind::Construct, std::move(loc)), typeName(std::move(name)), args(std::move(a)) {}
};

// `n => expression`, only as the argument of filter() or map(): it is expanded in place, so it
// can read the local variables around it.
struct LambdaExpr : Expr {
    std::string param;
    ExprPtr body;
    Type resultType;   // type of body, set by the semantic pass (map() needs it)
    LambdaExpr(Token loc, std::string p, ExprPtr b)
        : Expr(ExprKind::Lambda, std::move(loc)), param(std::move(p)), body(std::move(b)) {}
};

struct ArrayLiteralExpr : Expr {
    std::vector<ExprPtr> elements;
    ArrayLiteralExpr(Token loc, std::vector<ExprPtr> elems)
        : Expr(ExprKind::ArrayLiteral, std::move(loc)), elements(std::move(elems)) {}
};

struct MapLiteralExpr : Expr {
    // pairs of key-expression → value-expression
    std::vector<std::pair<ExprPtr, ExprPtr>> entries;
    MapLiteralExpr(Token loc, std::vector<std::pair<ExprPtr, ExprPtr>> e)
        : Expr(ExprKind::MapLiteral, std::move(loc)), entries(std::move(e)) {}
};

// ------------------------------------------------------------
// Statements
// ------------------------------------------------------------
enum class StmtKind {
    Block, Expr, VarDecl, If, While, DoWhile, For, Switch, Return, Break, Continue,
    Try, Throw, Empty,
    GlobalInit      // marker (entry file only): run the initializer of a top-level variable here
};

struct Stmt {
    StmtKind kind;
    Token location;
    explicit Stmt(StmtKind k, Token loc) : kind(k), location(std::move(loc)) {}
    virtual ~Stmt() = default;
};

struct BlockStmt : Stmt {
    std::vector<StmtPtr> statements;
    BlockStmt(Token loc, std::vector<StmtPtr> stmts)
        : Stmt(StmtKind::Block, std::move(loc)), statements(std::move(stmts)) {}
};

struct ExprStmt : Stmt {
    ExprPtr expr;
    ExprStmt(Token loc, ExprPtr e)
        : Stmt(StmtKind::Expr, std::move(loc)), expr(std::move(e)) {}
};

struct VarDeclStmt : Stmt {
    bool isConst = false;
    bool isStatic = false;          // `static int n;` inside a function: one shared variable, 0 / "" by default
    Type type;
    std::string name;
    ExprPtr initializer;            // may be null
    // Top-level variable of the entry file (main.nz): its initializer is NOT run before the program
    // starts but at the position of its GlobalInitStmt, so top-level code runs in source order.
    bool initInPlace = false;
    VarDeclStmt(Token loc, bool c, Type t, std::string n, ExprPtr init)
        : Stmt(StmtKind::VarDecl, std::move(loc)), isConst(c), type(std::move(t)),
          name(std::move(n)), initializer(std::move(init)) {}
};

// Position of a top-level variable's initialization inside the program body (see VarDeclStmt::initInPlace).
struct GlobalInitStmt : Stmt {
    VarDeclStmt* var;               // not owned: belongs to the GlobalDecl
    GlobalInitStmt(Token loc, VarDeclStmt* v) : Stmt(StmtKind::GlobalInit, std::move(loc)), var(v) {}
};

struct IfStmt : Stmt {
    ExprPtr condition;
    StmtPtr thenBranch;
    StmtPtr elseBranch;             // may be null
    IfStmt(Token loc, ExprPtr cond, StmtPtr thenB, StmtPtr elseB)
        : Stmt(StmtKind::If, std::move(loc)), condition(std::move(cond)),
          thenBranch(std::move(thenB)), elseBranch(std::move(elseB)) {}
};

struct WhileStmt : Stmt {
    ExprPtr condition;
    StmtPtr body;
    WhileStmt(Token loc, ExprPtr cond, StmtPtr b)
        : Stmt(StmtKind::While, std::move(loc)), condition(std::move(cond)), body(std::move(b)) {}
};

struct DoWhileStmt : Stmt {
    StmtPtr body;
    ExprPtr condition;
    DoWhileStmt(Token loc, StmtPtr b, ExprPtr cond)
        : Stmt(StmtKind::DoWhile, std::move(loc)), body(std::move(b)), condition(std::move(cond)) {}
};

struct ForStmt : Stmt {
    StmtPtr init;                   // may be null (or VarDecl / Expr)
    ExprPtr condition;              // may be null
    ExprPtr increment;              // may be null
    StmtPtr body;
    ForStmt(Token loc, StmtPtr i, ExprPtr c, ExprPtr inc, StmtPtr b)
        : Stmt(StmtKind::For, std::move(loc)), init(std::move(i)), condition(std::move(c)),
          increment(std::move(inc)), body(std::move(b)) {}
};

struct SwitchCase {
    ExprPtr value;                  // null → default
    std::vector<StmtPtr> body;
};

struct SwitchStmt : Stmt {
    ExprPtr condition;
    std::vector<SwitchCase> cases;
    SwitchStmt(Token loc, ExprPtr cond, std::vector<SwitchCase> cs)
        : Stmt(StmtKind::Switch, std::move(loc)), condition(std::move(cond)), cases(std::move(cs)) {}
};

struct ReturnStmt : Stmt {
    ExprPtr value;                  // may be null (void return)
    ReturnStmt(Token loc, ExprPtr v)
        : Stmt(StmtKind::Return, std::move(loc)), value(std::move(v)) {}
};

struct BreakStmt : Stmt {
    explicit BreakStmt(Token loc) : Stmt(StmtKind::Break, std::move(loc)) {}
};

struct ContinueStmt : Stmt {
    explicit ContinueStmt(Token loc) : Stmt(StmtKind::Continue, std::move(loc)) {}
};

// try { body } catch (Kind? name) { catchBody } finally { finallyBody }
//   * the catch clause and the finally clause are each optional, but at least one is required
//   * catchKind: exception class handled by the catch ("" = every exception: `string` / untyped /
//     `Exception`); set by the semantic pass, the catch variable is then a string (the message)
//     with the extra members getMessage() / getName()
//   * finallyBody runs on every way out of the statement: normal end, catch end, an exception
//     that is not caught, and return / break / continue
struct TryStmt : Stmt {
    StmtPtr body;
    Type catchType;                 // default: string
    std::string catchName;          // empty when there is no catch clause
    StmtPtr catchBody;              // null when there is no catch clause
    StmtPtr finallyBody;            // null when there is no finally clause
    std::string catchKind;
    TryStmt(Token loc, StmtPtr b, Type ct, std::string cn, StmtPtr cb, StmtPtr fb = nullptr)
        : Stmt(StmtKind::Try, std::move(loc)), body(std::move(b)),
          catchType(std::move(ct)), catchName(std::move(cn)), catchBody(std::move(cb)),
          finallyBody(std::move(fb)) {}
};

struct ThrowStmt : Stmt {
    ExprPtr value;                  // message (string preferred)
    ThrowStmt(Token loc, ExprPtr v)
        : Stmt(StmtKind::Throw, std::move(loc)), value(std::move(v)) {}
};

struct EmptyStmt : Stmt {
    explicit EmptyStmt(Token loc) : Stmt(StmtKind::Empty, std::move(loc)) {}
};

// ------------------------------------------------------------
// Declarations (top-level & class members)
// ------------------------------------------------------------
enum class AccessLevel {
    Public, Protected, Private
};

enum class DeclKind {
    Import, Package, Function, Class, Interface, Struct, Enum, Field, Method, Constructor, Global
};

struct Decl {
    DeclKind kind;
    Token location;
    explicit Decl(DeclKind k, Token loc) : kind(k), location(std::move(loc)) {}
    virtual ~Decl() = default;
};

struct ImportDecl : Decl {
    std::string path;               // "lib/math.nz" or dotted "nz.math"
    bool isPackageStyle = false;    // true when written as import nz.math;
    ImportDecl(Token loc, std::string p, bool pkg = false)
        : Decl(DeclKind::Import, std::move(loc)), path(std::move(p)), isPackageStyle(pkg) {}
};

struct PackageDecl : Decl {
    std::string name;               // e.g. "nz.math"
    PackageDecl(Token loc, std::string n)
        : Decl(DeclKind::Package, std::move(loc)), name(std::move(n)) {}
};

struct Param {
    Type type;
    std::string name;
    std::shared_ptr<Expr> defaultValue;           // may be null
};

struct FunctionDecl : Decl {
    Type returnType;
    std::string name;
    std::vector<std::string> typeParams;   // <T, U>  (empty = non-generic)
    std::vector<Param> params;
    StmtPtr body;                   // null for abstract / interface
    bool isStatic = false;
    bool isOverride = false;
    bool isExtern = false;             // C ABI function imported from a native library
    AccessLevel access = AccessLevel::Public;      // methods default public (set by the parser)

    FunctionDecl(Token loc, Type ret, std::string n, std::vector<Param> p, StmtPtr b)
        : Decl(DeclKind::Function, std::move(loc)), returnType(std::move(ret)),
          name(std::move(n)), params(std::move(p)), body(std::move(b)) {}
};

// Top-level variable: `int kaonty = 0;`
struct GlobalDecl : Decl {
    std::unique_ptr<VarDeclStmt> var;
    GlobalDecl(Token loc, std::unique_ptr<VarDeclStmt> v)
        : Decl(DeclKind::Global, std::move(loc)), var(std::move(v)) {}
};

struct FieldDecl : Decl {
    bool isStatic = false;
    bool isConst = false;
    AccessLevel access = AccessLevel::Protected;   // default protected
    Type type;
    std::string name;
    ExprPtr initializer;

    FieldDecl(Token loc, Type t, std::string n, ExprPtr init)
        : Decl(DeclKind::Field, std::move(loc)), type(std::move(t)),
          name(std::move(n)), initializer(std::move(init)) {}
};

struct ConstructorDecl : Decl {
    std::string className;
    std::vector<Param> params;
    StmtPtr body;
    AccessLevel access = AccessLevel::Public;      // constructors default public

    ConstructorDecl(Token loc, std::string cn, std::vector<Param> p, StmtPtr b)
        : Decl(DeclKind::Constructor, std::move(loc)), className(std::move(cn)),
          params(std::move(p)), body(std::move(b)) {}
};

struct ClassDecl : Decl {
    std::string name;
    std::vector<std::string> typeParams;        // <T> or <K, V>
    std::string baseClass;                      // extends
    std::vector<std::string> interfaces;        // implements
    bool isAbstract = false;
    std::vector<DeclPtr> members;               // fields, methods, constructors

    ClassDecl(Token loc, std::string n)
        : Decl(DeclKind::Class, std::move(loc)), name(std::move(n)) {}
};

struct InterfaceDecl : Decl {
    std::string name;
    std::vector<std::string> typeParams;
    std::vector<std::string> parents;           // extends A, B  (interface inheritance)
    std::vector<DeclPtr> members;               // method signatures only

    InterfaceDecl(Token loc, std::string n)
        : Decl(DeclKind::Interface, std::move(loc)), name(std::move(n)) {}
};

struct StructDecl : Decl {
    std::string name;
    std::vector<std::string> typeParams;
    std::vector<DeclPtr> members;               // fields mainly

    StructDecl(Token loc, std::string n)
        : Decl(DeclKind::Struct, std::move(loc)), name(std::move(n)) {}
};

// enum Name { A, B, C }
struct EnumDecl : Decl {
    std::string name;
    std::vector<std::string> variants;          // ordered; underlying value = index

    EnumDecl(Token loc, std::string n)
        : Decl(DeclKind::Enum, std::move(loc)), name(std::move(n)) {}
};

// ------------------------------------------------------------
// Compilation Unit
// ------------------------------------------------------------
struct CompilationUnit {
    std::vector<DeclPtr> declarations;
    std::string filename;
    // Thread, Lock and Future<T> belong to the package nz.system: programs must `import nz.system;`.
    // The nzc driver sets this to false when the import is missing; true (the default) keeps them
    // available to code that embeds the analyzer / code generator directly (unit tests...).
    bool systemImported = true;
};

} // namespace nz
