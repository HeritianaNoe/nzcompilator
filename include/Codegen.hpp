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
    ClassDecl* currentClass_ = nullptr;

    // Symbol → LLVM value mapping (named values in current scopes)
    std::unordered_map<std::string, llvm::Value*> namedValues_;
    // Class name → LLVM StructType
    std::unordered_map<std::string, llvm::StructType*> classTypes_;
    // Class name → ordered field names (index 0 in StructType is vtable ptr, fields start at 1)
    std::unordered_map<std::string, std::unordered_map<std::string, unsigned>> classFieldIndices_;
    // Function name → LLVM Function
    std::unordered_map<std::string, llvm::Function*> functions_;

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
    void genClass(ClassDecl* cls);
    void genFunction(FunctionDecl* fn, bool isMethod = false);
    void genConstructor(ConstructorDecl* ctor, ClassDecl* cls);
    void genMain(FunctionDecl* mainFn);

    // Statements
    void genStmt(Stmt* s);
    void genBlock(BlockStmt* b);
    void genVarDecl(VarDeclStmt* v);
    void genIf(IfStmt* i);
    void genWhile(WhileStmt* w);
    void genFor(ForStmt* f);
    void genReturn(ReturnStmt* r);

    // Expressions → Value*
    llvm::Value* genExpr(Expr* e);
    llvm::Value* genLiteral(LiteralExpr* lit);
    llvm::Value* genIdent(IdentExpr* id);
    llvm::Value* genBinary(BinaryExpr* b);
    llvm::Value* genUnary(UnaryExpr* u);
    llvm::Value* genAssign(AssignExpr* a);
    llvm::Value* genCall(CallExpr* c);
    llvm::Value* genMember(MemberExpr* m);
    llvm::Value* genNew(NewExpr* n);
    llvm::Value* genTernary(TernaryExpr* t);

    // Helpers
    void declareRuntimeHelpers();
    llvm::Value* getOrCreateString(const std::string& s);
    llvm::AllocaInst* createEntryBlockAlloca(llvm::Function* fn, llvm::Type* ty, const std::string& name);
    llvm::Value* toConditionI1(llvm::Value* val);
    llvm::Value* coerceValue(llvm::Value* val, llvm::Type* targetTy);
};

} // namespace nz