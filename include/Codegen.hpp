#pragma once
#include "AST.hpp"
#include "Symbol.hpp"
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/Value.h>
#include <llvm/IR/Type.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Verifier.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/IR/GlobalVariable.h>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace nz {

class Codegen {
public:
    Codegen(const std::string& moduleName = "nz_module");

    // Generate IR for a whole compilation unit
    bool generate(CompilationUnit& unit);

    // Emit LLVM IR text to file or stdout
    bool emitIR(const std::string& filename = "");
    /// Override the target triple written in the IR (default: host triple).
    void setTargetTriple(const std::string& triple) { targetTriple_ = triple; }

    // Emit object file (.o) via TargetMachine (simple path)
    bool emitObject(const std::string& filename);

    llvm::Module* getModule() { return module_.get(); }
    void dump() { module_->print(llvm::outs(), nullptr); }

private:
    std::string targetTriple_;
    std::unique_ptr<llvm::LLVMContext> context_;
    std::unique_ptr<llvm::Module> module_;
    std::unique_ptr<llvm::IRBuilder<>> builder_;

    // Current function / block
    llvm::Function* currentFn_ = nullptr;

    // Symbol → LLVM value mapping (named values in current function)
    std::unordered_map<std::string, llvm::Value*> namedValues_;
    // Static (declared) type of each local / parameter, used for dispatch & field access
    std::unordered_map<std::string, Type> localTypes_;
    // Free function name → LLVM Function
    std::unordered_map<std::string, llvm::Function*> functions_;
    // Free function name → declarations (overloads allowed)
    std::unordered_map<std::string, std::vector<FunctionDecl*>> freeFns_;
    // Specialized free functions: mangled name → LLVM Function (e.g. identity_int)
    std::unordered_map<std::string, llvm::Function*> specializedFns_;
    // Specialized methods: "List$int$add" → LLVM Function
    std::unordered_map<std::string, llvm::Function*> specializedMethods_;

    // ---- Class model -------------------------------------------------------
    struct FieldInfo {
        std::string name;
        Type type;
        unsigned index = 0;         // index in the LLVM struct (0 = vtable pointer)
        Expr* init = nullptr;       // default value expression (may be null)
    };
    struct MethodInfo {
        FunctionDecl* decl = nullptr;           // primary / first
        llvm::Function* fn = nullptr;           // primary LLVM fn
        std::vector<FunctionDecl*> overloads;   // additional overloads
        std::vector<llvm::Function*> overloadFns;
    };
    struct ClassInfo {
        std::string name;                       // "List" (template) or "List_int" (specialized)
        std::string templateName;               // original generic name when specialized
        std::vector<std::string> typeParams;    // <T> or <K,V> for templates
        std::vector<Type> typeArgs;             // concrete args for specialized instances
        std::string base;
        std::vector<std::string> interfaces;
        bool isStruct = false;
        bool isAbstract = false;
        bool isTemplate = false;                // true = generic template, bodies not emitted
        std::vector<DeclPtr>* members = nullptr;
        llvm::StructType* st = nullptr;
        std::vector<llvm::Type*> elems;                  // struct layout (base first)
        std::unordered_map<std::string, FieldInfo> fields;   // own + inherited
        std::vector<std::string> ownFieldOrder;
        std::unordered_map<std::string, MethodInfo> methods; // declared in this class
        ConstructorDecl* ctor = nullptr;
        llvm::GlobalVariable* vtable = nullptr;
        llvm::Function* fieldInit = nullptr;   // void(ptr this)
        llvm::Function* init = nullptr;        // void(ptr this, ctor params...)
        llvm::Function* ctorFn = nullptr;      // ptr(ctor params...)  allocate + init
        bool layoutDone = false;
        bool bodiesDone = false;
    };
    std::map<std::string, ClassInfo> classes_;
    // Active type-parameter substitution while generating a specialized method body
    std::unordered_map<std::string, Type> currentSubst_;
    // interface name → (method name → signature)
    std::map<std::string, std::map<std::string, FunctionDecl*>> ifaces_;
    // enum name → (variant name → underlying integer index)
    std::unordered_map<std::string, std::unordered_map<std::string, int>> enumVariants_;
    // One vtable slot per distinct method name (shared by all classes & interfaces)
    std::vector<std::string> slotNames_;
    std::unordered_map<std::string, unsigned> slotIndex_;

    ClassInfo* currentInfo_ = nullptr;   // class whose method / ctor is being generated
    bool inInit_ = false;                // generating a constructor body (super call allowed)

    // Loop stack for break / continue: each entry holds (continueTarget, breakTarget)
    struct LoopCtx {
        llvm::BasicBlock* continueBB = nullptr;
        llvm::BasicBlock* breakBB = nullptr;
        int tryDepth = 0;
    };
    std::vector<LoopCtx> loopStack_;
    struct BreakCtx {
        llvm::BasicBlock* breakBB = nullptr;
        int tryDepth = 0;
    };
    std::vector<BreakCtx> breakStack_;

    // Active try frames of the current function, innermost last. Each entry is the finally body of
    // the try statement that owns the frame, or null for a frame without finally. return / break /
    // continue leave through unwindTryTo(), which pops the frames and runs the finally bodies.
    std::vector<Stmt*> tryStack_;
    int tryDepth() const { return static_cast<int>(tryStack_.size()); }
    void unwindTryTo(int targetDepth);
    void emitTryEnter(llvm::BasicBlock* bodyBB, llvm::BasicBlock* catchBB);
    void genTryCatch(TryStmt* t, llvm::BasicBlock* coreAfterBB);

    // Class model helpers
    ClassInfo* findClass(const std::string& name);
    ClassInfo* classOfType(const Type& t);
    void registerSlot(const std::string& method);
    void buildLayout(ClassInfo& ci);
    FunctionDecl* findSig(const std::string& cls, const std::string& method);
    // Static method `name` declared in `start` or one of its base classes (nullptr if none).
    MethodInfo* findStaticMethod(ClassInfo* start, const std::string& name);
    llvm::Value* emitStaticCall(MethodInfo* mi, CallExpr* c);
    FunctionDecl* findSigAnywhere(const std::string& method);
    FunctionDecl* pickOverload(const std::string& cls, const std::string& method, CallExpr* c);
    bool isOverridden(const std::string& cls, const std::string& method, const std::string& signature);
    llvm::Function* findImpl(const std::string& cls, const std::string& method);
    llvm::FunctionType* methodType(FunctionDecl* fd);
    bool classHasField(ClassInfo* ci, const std::string& name) const;
    llvm::Value* fieldAddr(llvm::Value* obj, ClassInfo* ci, const std::string& field, Type* outType, llvm::Type** outLLVM);
    ClassInfo* classWithField(const std::string& field);

    // Static typing helper
    Type typeOf(Expr* e);

    // L-values (variables, fields, array elements)
    struct LValue {
        llvm::Value* addr = nullptr;     // variable / field address
        llvm::Type* ty = nullptr;        // type of the stored value
        bool isIndex = false;
        Type elem;
        llvm::Value* arr = nullptr;
        llvm::Value* idx = nullptr;
    };
    bool genLValue(Expr* target, LValue& lv);
    llvm::Value* loadLValue(const LValue& lv);
    void storeLValue(const LValue& lv, llvm::Value* v);
    llvm::Value* emitBinaryOp(TokenType op, llvm::Value* L, llvm::Value* R);
    llvm::Value* emitVirtualCall(llvm::Value* obj, FunctionDecl* sig, const std::string& method,
                                 std::vector<Expr*> args);
    llvm::Value* toStringValue(llvm::Value* v);
    std::string arrayDescriptor(const Type& elem);

    // Default values: int / double / bool have no null; strings default to "", objects and arrays to null
    llvm::Constant* zeroOf(llvm::Type* t);                     // 0, 0.0, false or a null pointer
    llvm::Constant* defaultOf(const Type& type, llvm::Type* t);   // zeroOf, but "" for string
    llvm::Value* requireObject(llvm::Value* obj);
    llvm::Value* stringify(Expr* e, llvm::Value* v);           // uses toString() of objects
    llvm::Value* rt(const char* name, std::vector<llvm::Value*> args);
    llvm::Value* callRuntime(llvm::Function* fn, std::vector<llvm::Value*> args, const char* name = "");

    // Arrays: int/bool -> 32-bit slots, string -> string array, others -> 64-bit slots
    llvm::Value* toWide(llvm::Value* v);
    llvm::Value* arrayPush(llvm::Value* arr, llvm::Value* v, const Type& elem);
    llvm::Value* genArrayFilter(llvm::Value* arr, LambdaExpr* fn, const Type& elem);
    llvm::Value* genArrayMap(llvm::Value* arr, LambdaExpr* fn, const Type& elem);
    Type mappedType(LambdaExpr* fn, const Type& elem);   // element type of arr.map(fn)

    // Threads / locks
    llvm::Value* genThread(ConstructExpr* n);
    llvm::Value* genThreadPoolSubmit(MemberExpr* receiver, CallExpr* call);
    llvm::Value* genFuture(ConstructExpr* n);          // Future<T>(function, args...)
    llvm::Value* toFutureSlot(llvm::Value* v);         // any value -> i64
    llvm::Value* fromFutureSlot(llvm::Value* slot, llvm::Type* ty);
    bool isBuiltinClass(const std::string& n, const char* which);
    llvm::Value* codegenError(const Token& at, const std::string& msg);

    std::vector<VarDeclStmt*> globals_;
    std::unordered_map<std::string, llvm::GlobalVariable*> globalValues_;
    std::unordered_map<std::string, llvm::Function*> trampolines_;

    // Function body helpers
    void beginFunction(llvm::Function* fn, const std::vector<Param>& params, bool hasThis);
    void endFunction(llvm::Function* fn);

    // Runtime helpers
    llvm::Function* printfFn_ = nullptr;
    llvm::Function* mallocFn_ = nullptr;

    // Type mapping
    llvm::Type* toLLVMType(const Type& t);
    llvm::Type* intTy();
    llvm::Type* boolTy();
    llvm::Type* doubleTy();
    llvm::Type* voidTy();
    llvm::Type* ptrTy();          // opaque pointer (LLVM 15+)
    llvm::Type* i8PtrTy();

    // Declarations
    void genDecl(Decl* d);
    void genClassBodies(ClassInfo& ci);
    void declareClassFunctions(ClassInfo& ci);
    void genFieldInit(ClassInfo& ci);
    void genInit(ClassInfo& ci);
    void genCtorWrapper(ClassInfo& ci);
    void genFunction(FunctionDecl* fn);
    void genMain(FunctionDecl* mainFn);
    void genGlobalInit(VarDeclStmt* g);

    // Statements
    void genStmt(Stmt* s);
    llvm::Value* locationSlot(llvm::Function& fn);
    void markLocation(const Token& at);   // "file:line" for uncaught exceptions
    void restoreLocationOnReturn();       // a callee must not leave its own line behind
    void genBlock(BlockStmt* b);
    void genVarDecl(VarDeclStmt* v);
    void genIf(IfStmt* i);
    void genWhile(WhileStmt* w);
    void genFor(ForStmt* f);
    void genDoWhile(DoWhileStmt* w);
    void genSwitch(SwitchStmt* sw);
    FieldDecl* staticConst(MemberExpr* m);
    FieldDecl* staticConstIdent(const std::string& name);
    int builtinBase(MemberExpr* m);   // Base.Bin / Oct / Dec / Hex, 0 if not one
    bool failed_ = false;             // an error was reported during generation
    void genReturn(ReturnStmt* r);
    void genBreak(BreakStmt* b);
    void genContinue(ContinueStmt* c);
    void genTry(TryStmt* t);
    void genThrow(ThrowStmt* t);

    // Expressions → Value*
    llvm::Value* genExpr(Expr* e);
    llvm::Value* genLiteral(LiteralExpr* lit);
    llvm::Value* genIdent(IdentExpr* id);
    llvm::Value* genBinary(BinaryExpr* b);
    llvm::Value* genUnary(UnaryExpr* u);
    llvm::Value* genAssign(AssignExpr* a);
    bool isMapExpr(Expr* e);
    llvm::Value* genMapCall(IndexExpr* ix, const char* method, ExprPtr* value);
    llvm::Value* genCall(CallExpr* c);
    llvm::Value* genMember(MemberExpr* m);
    llvm::Value* genConstruct(ConstructExpr* n);
    llvm::Value* genTernary(TernaryExpr* t);
    llvm::Value* genArrayLiteral(ArrayLiteralExpr* lit, int forceStr, const Type* declElem = nullptr);

    // Helpers
    void declareRuntimeHelpers();
    llvm::Value* getOrCreateString(const std::string& s);
    llvm::AllocaInst* createEntryBlockAlloca(llvm::Function* fn, llvm::Type* ty, const std::string& name);
    llvm::Value* toConditionI1(llvm::Value* val);
    llvm::Value* coerceValue(llvm::Value* val, llvm::Type* targetTy);

    // Generic monomorphization helpers
    std::string mangleType(const Type& t);
    std::string mangleFunction(const std::string& name, const std::vector<Param>& params);
    Type substituteType(const Type& t, const std::unordered_map<std::string, Type>& subst);
    std::unordered_map<std::string, Type> buildSubst(const std::vector<std::string>& typeParams,
                                                      const std::vector<Type>& typeArgs);
    llvm::Function* getOrSpecializeFreeFn(FunctionDecl* fn, const std::vector<Type>& concreteArgs);
    ClassInfo* getOrSpecializeClass(const std::string& templateName, const std::vector<Type>& typeArgs);
    void specializeClassBodies(ClassInfo& ci);
    llvm::FunctionType* methodTypeSubst(FunctionDecl* fd, const std::unordered_map<std::string, Type>& subst);
    Type resolveType(const Type& t);  // apply currentSubst_ if active

    // Element kind helpers (shared by Class / Stmt / Expr)
    static int elemKindOf(const Type& e);
    static int arrayElemIsString(const Type& t);
    // Element kind helpers (shared by Class / Stmt / Expr)
    static bool isBoolTy(llvm::Type* t) { return t->isIntegerTy(1) || t->isIntegerTy(8); }
};


} // namespace nz