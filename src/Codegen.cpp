#include "Codegen.hpp"
#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/GlobalVariable.h>
#include <llvm/Support/TargetSelect.h>
#include <llvm/Target/TargetMachine.h>
#include <llvm/MC/TargetRegistry.h>
#include <llvm/Support/CodeGen.h>
#include <llvm/TargetParser/Host.h>
#include <llvm/IR/LegacyPassManager.h>
#include <iostream>
#include <system_error>

namespace nz {

Codegen::Codegen(const std::string& moduleName) {
    context_ = std::make_unique<llvm::LLVMContext>();
    module_  = std::make_unique<llvm::Module>(moduleName, *context_);
    builder_ = std::make_unique<llvm::IRBuilder<>>(*context_);

    declareRuntimeHelpers();
}

llvm::Type* Codegen::intTy()    { return llvm::Type::getInt32Ty(*context_); }
llvm::Type* Codegen::boolTy()   { return llvm::Type::getInt1Ty(*context_); }
llvm::Type* Codegen::doubleTy() { return llvm::Type::getDoubleTy(*context_); }
llvm::Type* Codegen::voidTy()   { return llvm::Type::getVoidTy(*context_); }
llvm::Type* Codegen::ptrTy()    { return llvm::PointerType::getUnqual(*context_); }
llvm::Type* Codegen::i8PtrTy()  { return llvm::PointerType::getUnqual(llvm::Type::getInt8Ty(*context_)); }

llvm::Type* Codegen::toLLVMType(const Type& t) {
    switch (t.kind) {
        case TypeKind::Int:     return intTy();
        case TypeKind::Bool:    return boolTy();
        case TypeKind::Double:  return doubleTy();
        case TypeKind::Void:    return voidTy();
        case TypeKind::String:  return i8PtrTy();   // C string for simplicity
        case TypeKind::Null:    return ptrTy();
        case TypeKind::Array:   return ptrTy();     // opaque pointer to heap array
        case TypeKind::Class:
        case TypeKind::Struct: {
            auto it = classTypes_.find(t.name);
            if (it != classTypes_.end()) return it->second;
            // forward: opaque struct pointer
            return ptrTy();
        }
        default:
            return ptrTy();
    }
}

void Codegen::declareRuntimeHelpers() {
    auto* i8p = i8PtrTy();
    auto* i32 = intTy();
    auto* i64 = llvm::Type::getInt64Ty(*context_);
    auto* voidT = voidTy();

    // printf / malloc (fallback)
    auto* printfTy = llvm::FunctionType::get(i32, {i8p}, true);
    printfFn_ = llvm::Function::Create(printfTy, llvm::Function::ExternalLinkage, "printf", *module_);
    auto* mallocTy = llvm::FunctionType::get(i8p, {i64}, false);
    mallocFn_ = llvm::Function::Create(mallocTy, llvm::Function::ExternalLinkage, "malloc", *module_);

    // nz runtime
    auto declare = [&](const char* name, llvm::FunctionType* ty) {
        return llvm::Function::Create(ty, llvm::Function::ExternalLinkage, name, *module_);
    };
    declare("nz_write", llvm::FunctionType::get(voidT, {i8p}, false));
    declare("nz_write_int", llvm::FunctionType::get(voidT, {i32}, false));
    declare("nz_write_str", llvm::FunctionType::get(voidT, {i8p}, false));
    declare("nz_int_array_new", llvm::FunctionType::get(ptrTy(), {}, false));
    declare("nz_int_array_push", llvm::FunctionType::get(voidT, {ptrTy(), i32}, false));
    declare("nz_int_array_length", llvm::FunctionType::get(i32, {ptrTy()}, false));
    declare("nz_int_array_is_empty", llvm::FunctionType::get(boolTy(), {ptrTy()}, false));
    declare("nz_int_array_get", llvm::FunctionType::get(i32, {ptrTy(), i32}, false));
    declare("nz_str_concat", llvm::FunctionType::get(i8p, {i8p, i8p}, false));
    declare("nz_str_from_int", llvm::FunctionType::get(i8p, {i32}, false));
    declare("nz_str_from_double", llvm::FunctionType::get(i8p, {doubleTy()}, false));
    declare("nz_str_from_bool", llvm::FunctionType::get(i8p, {boolTy()}, false));
    declare("nz_str_dup", llvm::FunctionType::get(i8p, {i8p}, false));
    declare("nz_str_array_new", llvm::FunctionType::get(ptrTy(), {}, false));
    declare("nz_str_array_push", llvm::FunctionType::get(voidT, {ptrTy(), i8p}, false));
    declare("nz_str_array_length", llvm::FunctionType::get(i32, {ptrTy()}, false));
    declare("nz_retain", llvm::FunctionType::get(voidT, {ptrTy()}, false));
    declare("nz_release", llvm::FunctionType::get(voidT, {ptrTy()}, false));
}

llvm::Value* Codegen::getOrCreateString(const std::string& s) {
    return builder_->CreateGlobalStringPtr(s);
}

llvm::AllocaInst* Codegen::createEntryBlockAlloca(llvm::Function* fn, llvm::Type* ty, const std::string& name) {
    llvm::IRBuilder<> tmp(&fn->getEntryBlock(), fn->getEntryBlock().begin());
    return tmp.CreateAlloca(ty, nullptr, name);
}

// ------------------------------------------------------------
// Entry
// ------------------------------------------------------------
bool Codegen::generate(CompilationUnit& unit) {
    // First pass: declare class types (opaque or with fields)
    for (auto& d : unit.declarations) {
        if (d->kind == DeclKind::Class) {
            auto* cls = static_cast<ClassDecl*>(d.get());
            // Simple layout: all fields as i32 / ptr for now (can refine later)
            std::vector<llvm::Type*> fieldTys;
            // First field: vtable pointer (for virtual dispatch)
            fieldTys.push_back(ptrTy());
            for (auto& m : cls->members) {
                if (m->kind == DeclKind::Field) {
                    auto* f = static_cast<FieldDecl*>(m.get());
                    fieldTys.push_back(toLLVMType(f->type));
                }
            }
            auto* st = llvm::StructType::create(*context_, fieldTys, cls->name);
            classTypes_[cls->name] = st;
        }
    }

    // Second pass: generate functions / methods / main
    for (auto& d : unit.declarations) {
        genDecl(d.get());
    }

    // Verify module
    std::string err;
    llvm::raw_string_ostream eos(err);
    if (llvm::verifyModule(*module_, &eos)) {
        std::cerr << "LLVM module verification failed:\n" << err << "\n";
        return false;
    }
    return true;
}

void Codegen::genDecl(Decl* d) {
    if (!d) return;
    switch (d->kind) {
        case DeclKind::Class:
            genClass(static_cast<ClassDecl*>(d));
            break;
        case DeclKind::Function: {
            auto* fn = static_cast<FunctionDecl*>(d);
            if (fn->name == "main") genMain(fn);
            else genFunction(fn, false);
            break;
        }
        default:
            break;
    }
}

void Codegen::genClass(ClassDecl* cls) {
    currentClass_ = cls;
    for (auto& m : cls->members) {
        if (m->kind == DeclKind::Method || m->kind == DeclKind::Function) {
            genFunction(static_cast<FunctionDecl*>(m.get()), true);
        } else if (m->kind == DeclKind::Constructor) {
            genConstructor(static_cast<ConstructorDecl*>(m.get()), cls);
        }
    }
    currentClass_ = nullptr;
}

void Codegen::genFunction(FunctionDecl* fn, bool /*isMethod*/) {
    std::vector<llvm::Type*> paramTys;
    for (auto& p : fn->params) {
        paramTys.push_back(toLLVMType(p.type));
    }
    auto* retTy = toLLVMType(fn->returnType);
    auto* fty = llvm::FunctionType::get(retTy, paramTys, false);

    std::string fullName = fn->name;
    if (currentClass_) fullName = currentClass_->name + "_" + fn->name;

    auto* llvmFn = llvm::Function::Create(fty, llvm::Function::ExternalLinkage, fullName, *module_);
    functions_[fullName] = llvmFn;

    // Name parameters
    unsigned idx = 0;
    for (auto& arg : llvmFn->args()) {
        arg.setName(fn->params[idx].name);
        ++idx;
    }

    if (!fn->body) return; // declaration only

    // Entry block
    auto* entry = llvm::BasicBlock::Create(*context_, "entry", llvmFn);
    builder_->SetInsertPoint(entry);
    currentFn_ = llvmFn;
    namedValues_.clear();

    // Allocas + store params
    idx = 0;
    for (auto& arg : llvmFn->args()) {
        auto* alloca = createEntryBlockAlloca(llvmFn, arg.getType(), arg.getName().str());
        builder_->CreateStore(&arg, alloca);
        namedValues_[arg.getName().str()] = alloca;
        ++idx;
    }

    genStmt(fn->body.get());

    // If no terminator, add ret void / ret 0
    if (!builder_->GetInsertBlock()->getTerminator()) {
        if (retTy->isVoidTy()) builder_->CreateRetVoid();
        else builder_->CreateRet(llvm::Constant::getNullValue(retTy));
    }

    currentFn_ = nullptr;
}

void Codegen::genConstructor(ConstructorDecl* ctor, ClassDecl* cls) {
    // Treat as function returning pointer to the class
    auto* stTy = classTypes_[cls->name];
    if (!stTy) return;

    std::vector<llvm::Type*> paramTys;
    for (auto& p : ctor->params) paramTys.push_back(toLLVMType(p.type));

    auto* fty = llvm::FunctionType::get(ptrTy(), paramTys, false);
    std::string name = cls->name + "_ctor";
    auto* llvmFn = llvm::Function::Create(fty, llvm::Function::ExternalLinkage, name, *module_);
    functions_[name] = llvmFn;

    unsigned idx = 0;
    for (auto& arg : llvmFn->args()) {
        arg.setName(ctor->params[idx].name);
        ++idx;
    }

    auto* entry = llvm::BasicBlock::Create(*context_, "entry", llvmFn);
    builder_->SetInsertPoint(entry);
    currentFn_ = llvmFn;
    namedValues_.clear();

    // Allocate object
    auto* size = llvm::ConstantExpr::getSizeOf(stTy);
    size = llvm::ConstantExpr::getTruncOrBitCast(size, llvm::Type::getInt64Ty(*context_));
    auto* mem = builder_->CreateCall(mallocFn_, {size}, "obj");
    auto* obj = builder_->CreateBitCast(mem, ptrTy(), "this");

    // Store params into namedValues (and optionally into fields later)
    idx = 0;
    for (auto& arg : llvmFn->args()) {
        auto* alloca = createEntryBlockAlloca(llvmFn, arg.getType(), arg.getName().str());
        builder_->CreateStore(&arg, alloca);
        namedValues_[arg.getName().str()] = alloca;
        ++idx;
    }
    namedValues_["this"] = obj;

    if (ctor->body) genStmt(ctor->body.get());

    builder_->CreateRet(obj);
    currentFn_ = nullptr;
}

void Codegen::genMain(FunctionDecl* mainFn) {
    // Force C-compatible main: i32 main()
    auto* fty = llvm::FunctionType::get(intTy(), false);
    auto* llvmFn = llvm::Function::Create(fty, llvm::Function::ExternalLinkage, "main", *module_);
    functions_["main"] = llvmFn;

    auto* entry = llvm::BasicBlock::Create(*context_, "entry", llvmFn);
    builder_->SetInsertPoint(entry);
    currentFn_ = llvmFn;
    namedValues_.clear();

    if (mainFn->body) genStmt(mainFn->body.get());

    if (!builder_->GetInsertBlock()->getTerminator()) {
        builder_->CreateRet(llvm::ConstantInt::get(intTy(), 0));
    }
    currentFn_ = nullptr;
}

// ------------------------------------------------------------
// Statements
// ------------------------------------------------------------
void Codegen::genStmt(Stmt* s) {
    if (!s) return;
    switch (s->kind) {
        case StmtKind::Block:   genBlock(static_cast<BlockStmt*>(s)); break;
        case StmtKind::VarDecl: genVarDecl(static_cast<VarDeclStmt*>(s)); break;
        case StmtKind::Expr: {
            auto* e = static_cast<ExprStmt*>(s);
            genExpr(e->expr.get());
            break;
        }
        case StmtKind::If:      genIf(static_cast<IfStmt*>(s)); break;
        case StmtKind::While:   genWhile(static_cast<WhileStmt*>(s)); break;
        case StmtKind::For:     genFor(static_cast<ForStmt*>(s)); break;
        case StmtKind::Return:  genReturn(static_cast<ReturnStmt*>(s)); break;
        default: break;
    }
}

void Codegen::genBlock(BlockStmt* b) {
    for (auto& st : b->statements) genStmt(st.get());
}

void Codegen::genVarDecl(VarDeclStmt* v) {
    llvm::Type* ty = toLLVMType(v->type);
    auto* alloca = createEntryBlockAlloca(currentFn_, ty, v->name);
    namedValues_[v->name] = alloca;

    if (v->initializer) {
        llvm::Value* init = genExpr(v->initializer.get());
        if (init) {
            // Simple bitcast / trunc if needed
            if (init->getType() != ty && ty->isIntegerTy() && init->getType()->isIntegerTy()) {
                init = builder_->CreateIntCast(init, ty, true);
            }
            builder_->CreateStore(init, alloca);
        }
    } else {
        // default zero / null
        builder_->CreateStore(llvm::Constant::getNullValue(ty), alloca);
    }
}

void Codegen::genIf(IfStmt* i) {
    llvm::Value* cond = genExpr(i->condition.get());
    if (!cond) return;
    if (cond->getType()->isIntegerTy(32)) {
        cond = builder_->CreateICmpNE(cond, llvm::ConstantInt::get(intTy(), 0), "ifcond");
    }

    auto* thenBB = llvm::BasicBlock::Create(*context_, "then", currentFn_);
    auto* elseBB = llvm::BasicBlock::Create(*context_, "else", currentFn_);
    auto* mergeBB = llvm::BasicBlock::Create(*context_, "ifcont", currentFn_);

    builder_->CreateCondBr(cond, thenBB, elseBB);

    builder_->SetInsertPoint(thenBB);
    genStmt(i->thenBranch.get());
    if (!builder_->GetInsertBlock()->getTerminator())
        builder_->CreateBr(mergeBB);

    builder_->SetInsertPoint(elseBB);
    if (i->elseBranch) genStmt(i->elseBranch.get());
    if (!builder_->GetInsertBlock()->getTerminator())
        builder_->CreateBr(mergeBB);

    builder_->SetInsertPoint(mergeBB);
}

void Codegen::genWhile(WhileStmt* w) {
    auto* condBB = llvm::BasicBlock::Create(*context_, "while.cond", currentFn_);
    auto* bodyBB = llvm::BasicBlock::Create(*context_, "while.body", currentFn_);
    auto* afterBB = llvm::BasicBlock::Create(*context_, "while.after", currentFn_);

    builder_->CreateBr(condBB);
    builder_->SetInsertPoint(condBB);
    llvm::Value* cond = genExpr(w->condition.get());
    if (cond && cond->getType()->isIntegerTy(32))
        cond = builder_->CreateICmpNE(cond, llvm::ConstantInt::get(intTy(), 0));
    builder_->CreateCondBr(cond, bodyBB, afterBB);

    builder_->SetInsertPoint(bodyBB);
    genStmt(w->body.get());
    if (!builder_->GetInsertBlock()->getTerminator())
        builder_->CreateBr(condBB);

    builder_->SetInsertPoint(afterBB);
}

void Codegen::genFor(ForStmt* f) {
    if (f->init) genStmt(f->init.get());

    auto* condBB = llvm::BasicBlock::Create(*context_, "for.cond", currentFn_);
    auto* bodyBB = llvm::BasicBlock::Create(*context_, "for.body", currentFn_);
    auto* incrBB = llvm::BasicBlock::Create(*context_, "for.incr", currentFn_);
    auto* afterBB = llvm::BasicBlock::Create(*context_, "for.after", currentFn_);

    builder_->CreateBr(condBB);
    builder_->SetInsertPoint(condBB);
    if (f->condition) {
        llvm::Value* cond = genExpr(f->condition.get());
        if (cond && cond->getType()->isIntegerTy(32))
            cond = builder_->CreateICmpNE(cond, llvm::ConstantInt::get(intTy(), 0));
        builder_->CreateCondBr(cond, bodyBB, afterBB);
    } else {
        builder_->CreateBr(bodyBB);
    }

    builder_->SetInsertPoint(bodyBB);
    genStmt(f->body.get());
    if (!builder_->GetInsertBlock()->getTerminator())
        builder_->CreateBr(incrBB);

    builder_->SetInsertPoint(incrBB);
    if (f->increment) genExpr(f->increment.get());
    builder_->CreateBr(condBB);

    builder_->SetInsertPoint(afterBB);
}

void Codegen::genReturn(ReturnStmt* r) {
    if (r->value) {
        llvm::Value* v = genExpr(r->value.get());
        if (v) builder_->CreateRet(v);
        else builder_->CreateRetVoid();
    } else {
        if (currentFn_->getReturnType()->isVoidTy())
            builder_->CreateRetVoid();
        else
            builder_->CreateRet(llvm::Constant::getNullValue(currentFn_->getReturnType()));
    }
}

// ------------------------------------------------------------
// Expressions
// ------------------------------------------------------------
llvm::Value* Codegen::genExpr(Expr* e) {
    if (!e) return nullptr;
    switch (e->kind) {
        case ExprKind::Literal:  return genLiteral(static_cast<LiteralExpr*>(e));
        case ExprKind::Ident:    return genIdent(static_cast<IdentExpr*>(e));
        case ExprKind::Binary:   return genBinary(static_cast<BinaryExpr*>(e));
        case ExprKind::Unary:    return genUnary(static_cast<UnaryExpr*>(e));
        case ExprKind::Assign:   return genAssign(static_cast<AssignExpr*>(e));
        case ExprKind::Call:     return genCall(static_cast<CallExpr*>(e));
        case ExprKind::Member:   return genMember(static_cast<MemberExpr*>(e));
        case ExprKind::New:      return genNew(static_cast<NewExpr*>(e));
        case ExprKind::Ternary:  return genTernary(static_cast<TernaryExpr*>(e));
        case ExprKind::This: {
            auto it = namedValues_.find("this");
            if (it != namedValues_.end()) return it->second;
            return nullptr;
        }
        case ExprKind::ArrayLiteral: {
            // [] or [1, 2, 3]  (int arrays for now)
            auto* lit = static_cast<ArrayLiteralExpr*>(e);
            auto* fn = module_->getFunction("nz_int_array_new");
            if (!fn) return llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(ptrTy()));
            llvm::Value* arr = builder_->CreateCall(fn, {}, "arr");
            if (auto* push = module_->getFunction("nz_int_array_push")) {
                for (auto& el : lit->elements) {
                    llvm::Value* v = genExpr(el.get());
                    if (v) builder_->CreateCall(push, {arr, v});
                }
            }
            return arr;
        }
        default:
            return nullptr;
    }
}


// Split an interpolated string like "Hello {name}, age {age}" into
 // alternating literal / expression-name parts and build a concat chain.
static std::vector<std::pair<bool, std::string>> splitInterpolation(const std::string& s) {
    std::vector<std::pair<bool, std::string>> parts; // false=lit, true=ident
    std::string cur;
    bool inBrace = false;
    for (size_t i = 0; i < s.size(); ++i) {
        char ch = s[i];
        if (!inBrace) {
            if (ch == '{') {
                if (!cur.empty()) { parts.push_back({false, cur}); cur.clear(); }
                inBrace = true;
            } else {
                cur.push_back(ch);
            }
        } else {
            if (ch == '}') {
                parts.push_back({true, cur});
                cur.clear();
                inBrace = false;
            } else {
                cur.push_back(ch);
            }
        }
    }
    if (!cur.empty()) parts.push_back({false, cur});
    return parts;
}

llvm::Value* Codegen::genLiteral(LiteralExpr* lit) {
    switch (lit->litKind) {
        case LiteralExpr::LitKind::Int:
            return llvm::ConstantInt::get(intTy(), std::stoll(lit->value));
        case LiteralExpr::LitKind::Double:
            return llvm::ConstantFP::get(doubleTy(), std::stod(lit->value));
        case LiteralExpr::LitKind::Bool:
            return llvm::ConstantInt::get(boolTy(), lit->value == "true" ? 1 : 0);
        case LiteralExpr::LitKind::String: {
            if (!lit->hasInterpolation) {
                return getOrCreateString(lit->value);
            }
            // Build concat chain: lit + to_str(var) + lit + ...
            auto parts = splitInterpolation(lit->value);
            llvm::Value* result = nullptr;
            auto* concatFn = module_->getFunction("nz_str_concat");
            auto* fromInt = module_->getFunction("nz_str_from_int");
            auto* dupFn = module_->getFunction("nz_str_dup");
            for (auto& [isExpr, text] : parts) {
                llvm::Value* piece = nullptr;
                if (!isExpr) {
                    piece = getOrCreateString(text);
                } else {
                    // Look up identifier in namedValues
                    auto it = namedValues_.find(text);
                    if (it != namedValues_.end()) {
                        llvm::Type* loadTy = intTy();
                        if (auto* ai = llvm::dyn_cast<llvm::AllocaInst>(it->second))
                            loadTy = ai->getAllocatedType();
                        llvm::Value* loaded = builder_->CreateLoad(loadTy, it->second, text);
                        if (loadTy->isIntegerTy(32) && fromInt)
                            piece = builder_->CreateCall(fromInt, {loaded});
                        else if (loadTy->isPointerTy())
                            piece = loaded;
                        else
                            piece = getOrCreateString("?");
                    } else {
                        piece = getOrCreateString("{" + text + "}");
                    }
                }
                if (!result) {
                    result = piece;
                } else if (concatFn && piece) {
                    result = builder_->CreateCall(concatFn, {result, piece}, "istr");
                }
            }
            return result ? result : getOrCreateString(lit->value);
        }
        case LiteralExpr::LitKind::Null:
            return llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(ptrTy()));
    }
    return nullptr;
}

llvm::Value* Codegen::genIdent(IdentExpr* id) {
    auto it = namedValues_.find(id->name);
    if (it == namedValues_.end()) {
        if (auto* f = module_->getFunction(id->name)) return f;
        return nullptr;
    }
    // With opaque pointers we assume i32 for most local vars in this step.
    // A full implementation keeps a map<AllocaInst*, Type*>.
    llvm::Type* loadTy = intTy();
    if (auto* ai = llvm::dyn_cast<llvm::AllocaInst>(it->second)) {
        loadTy = ai->getAllocatedType();
    }
    return builder_->CreateLoad(loadTy, it->second, id->name);
}


llvm::Value* Codegen::genBinary(BinaryExpr* b) {
    llvm::Value* L = genExpr(b->left.get());
    llvm::Value* R = genExpr(b->right.get());
    if (!L || !R) return nullptr;

    if (L->getType()->isIntegerTy() && R->getType()->isIntegerTy() &&
        L->getType() != R->getType()) {
        R = builder_->CreateIntCast(R, L->getType(), true);
    }

    switch (b->op) {
        case TokenType::Plus:    return builder_->CreateAdd(L, R, "add");
        case TokenType::Minus:   return builder_->CreateSub(L, R, "sub");
        case TokenType::Star:    return builder_->CreateMul(L, R, "mul");
        case TokenType::Slash:   return builder_->CreateSDiv(L, R, "div");
        case TokenType::EqEq:    return builder_->CreateICmpEQ(L, R, "eq");
        case TokenType::NotEq:   return builder_->CreateICmpNE(L, R, "ne");
        case TokenType::Lt:      return builder_->CreateICmpSLT(L, R, "lt");
        case TokenType::Le:      return builder_->CreateICmpSLE(L, R, "le");
        case TokenType::Gt:      return builder_->CreateICmpSGT(L, R, "gt");
        case TokenType::Ge:      return builder_->CreateICmpSGE(L, R, "ge");
        case TokenType::AndAnd:  return builder_->CreateAnd(L, R, "and");
        case TokenType::OrOr:    return builder_->CreateOr(L, R, "or");
        default: return nullptr;
    }
}

llvm::Value* Codegen::genUnary(UnaryExpr* u) {
    llvm::Value* v = genExpr(u->operand.get());
    if (!v) return nullptr;
    switch (u->op) {
        case TokenType::Minus:  return builder_->CreateNeg(v, "neg");
        case TokenType::Not:    return builder_->CreateNot(v, "not");
        default: return v;
    }
}

llvm::Value* Codegen::genAssign(AssignExpr* a) {
    llvm::Value* val = genExpr(a->value.get());
    if (!val) return nullptr;

    if (a->target->kind == ExprKind::Ident) {
        auto* id = static_cast<IdentExpr*>(a->target.get());
        auto it = namedValues_.find(id->name);
        if (it != namedValues_.end()) {
            builder_->CreateStore(val, it->second);
            return val;
        }
    }
    // Member assignment etc. – simplified
    return val;
}

llvm::Value* Codegen::genCall(CallExpr* c) {
    // write(...)
    if (c->callee->kind == ExprKind::Ident) {
        auto* id = static_cast<IdentExpr*>(c->callee.get());
        if (id->name == "write") {
            if (c->args.empty()) return nullptr;
            llvm::Value* first = genExpr(c->args[0].get());
            if (!first) return nullptr;
            if (first->getType()->isPointerTy()) {
                auto* fn = module_->getFunction("nz_write");
                if (fn) return builder_->CreateCall(fn, {first});
                auto* fmt = getOrCreateString("%s\n");
                return builder_->CreateCall(printfFn_, {fmt, first});
            } else if (first->getType()->isIntegerTy(32)) {
                auto* fn = module_->getFunction("nz_write_int");
                if (fn) return builder_->CreateCall(fn, {first});
                auto* fmt = getOrCreateString("%d\n");
                return builder_->CreateCall(printfFn_, {fmt, first});
            }
            return nullptr;
        }
    }

    // obj.method(...)  – member call
    if (c->callee->kind == ExprKind::Member) {
        auto* mem = static_cast<MemberExpr*>(c->callee.get());
        llvm::Value* obj = genExpr(mem->object.get());
        std::string method = mem->member;

        // int[] methods
        if (method == "push" && c->args.size() >= 1) {
            llvm::Value* val = genExpr(c->args[0].get());
            auto* fn = module_->getFunction("nz_int_array_push");
            if (fn && obj && val) return builder_->CreateCall(fn, {obj, val});
        }
        if (method == "length") {
            auto* fn = module_->getFunction("nz_int_array_length");
            if (fn && obj) return builder_->CreateCall(fn, {obj});
        }
        if (method == "isEmpty") {
            auto* fn = module_->getFunction("nz_int_array_is_empty");
            if (fn && obj) return builder_->CreateCall(fn, {obj});
        }
        // fallback: just evaluate object
        return obj;
    }

    // General call
    llvm::Value* callee = genExpr(c->callee.get());
    if (!callee) return nullptr;
    std::vector<llvm::Value*> args;
    for (auto& a : c->args) {
        llvm::Value* v = genExpr(a.get());
        if (v) args.push_back(v);
    }
    if (auto* f = llvm::dyn_cast<llvm::Function>(callee)) {
        return builder_->CreateCall(f, args);
    }
    return nullptr;
}

llvm::Value* Codegen::genMember(MemberExpr* m) {
    llvm::Value* obj = genExpr(m->object.get());
    if (!obj) return nullptr;
    if (m->member == "length") {
        auto* fn = module_->getFunction("nz_int_array_length");
        if (fn) return builder_->CreateCall(fn, {obj}, "len");
    }
    if (m->member == "isEmpty") {
        auto* fn = module_->getFunction("nz_int_array_is_empty");
        if (fn) return builder_->CreateCall(fn, {obj}, "empty");
    }
    // Class field access would use GEP here
    return obj;
}

llvm::Value* Codegen::genNew(NewExpr* n) {
    std::string ctorName = n->typeName + "_ctor";
    auto it = functions_.find(ctorName);
    if (it == functions_.end()) {
        // Fallback: just malloc a dummy size
        auto* size = llvm::ConstantInt::get(llvm::Type::getInt64Ty(*context_), 32);
        return builder_->CreateCall(mallocFn_, {size}, "newobj");
    }
    std::vector<llvm::Value*> args;
    for (auto& a : n->args) {
        llvm::Value* v = genExpr(a.get());
        if (v) args.push_back(v);
    }
    return builder_->CreateCall(it->second, args, "newobj");
}

llvm::Value* Codegen::genTernary(TernaryExpr* t) {
    // Lower as if-else with phi (simplified: just evaluate both – not short-circuit)
    llvm::Value* cond = genExpr(t->cond.get());
    llvm::Value* thenV = genExpr(t->thenExpr.get());
    llvm::Value* elseV = genExpr(t->elseExpr.get());
    if (!cond || !thenV || !elseV) return thenV;
    return builder_->CreateSelect(cond, thenV, elseV, "ternary");
}

// ------------------------------------------------------------
// Emit
// ------------------------------------------------------------
bool Codegen::emitIR(const std::string& filename) {
    // Tag the module with the host triple (x86_64-pc-windows-msvc on Windows,
    // x86_64-pc-linux-gnu on Linux) so clang produces the right ABI/object format.
    module_->setTargetTriple(targetTriple_.empty() ? llvm::sys::getDefaultTargetTriple() : targetTriple_);
    if (filename.empty()) {
        module_->print(llvm::outs(), nullptr);
        return true;
    }
    std::error_code ec;
    llvm::raw_fd_ostream os(filename, ec, llvm::sys::fs::OF_None);
    if (ec) {
        std::cerr << "Cannot open " << filename << ": " << ec.message() << "\n";
        return false;
    }
    module_->print(os, nullptr);
    return true;
}

bool Codegen::emitObject(const std::string& filename) {
    llvm::InitializeNativeTarget();
    llvm::InitializeNativeTargetAsmPrinter();
    llvm::InitializeNativeTargetAsmParser();

    auto targetTriple = llvm::sys::getDefaultTargetTriple();
    module_->setTargetTriple(targetTriple);

    std::string err;
    auto* target = llvm::TargetRegistry::lookupTarget(targetTriple, err);
    if (!target) {
        std::cerr << err << "\n";
        return false;
    }

    auto* tm = target->createTargetMachine(targetTriple, "generic", "", llvm::TargetOptions{}, std::nullopt);
    module_->setDataLayout(tm->createDataLayout());

    std::error_code ec;
    llvm::raw_fd_ostream dest(filename, ec, llvm::sys::fs::OF_None);
    if (ec) {
        std::cerr << "Cannot open " << filename << "\n";
        return false;
    }

    llvm::legacy::PassManager pass;
    if (tm->addPassesToEmitFile(pass, dest, nullptr, llvm::CodeGenFileType::ObjectFile)) {
        std::cerr << "TargetMachine cannot emit object file\n";
        return false;
    }
    pass.run(*module_);
    dest.flush();
    return true;
}

} // namespace nz
