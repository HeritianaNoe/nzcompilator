#include "Codegen.hpp"
#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/GlobalVariable.h>
#include <llvm/IR/Instructions.h>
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
        case TypeKind::Struct:
        case TypeKind::Interface:
            // Opaque pointer for class/interface instances so values & parameters stay uniform `ptr`
            return ptrTy();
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

llvm::Value* Codegen::toConditionI1(llvm::Value* val) {
    if (!val) return nullptr;
    llvm::Type* ty = val->getType();
    if (ty->isIntegerTy(1)) return val;
    if (ty->isIntegerTy()) {
        return builder_->CreateICmpNE(val, llvm::ConstantInt::get(ty, 0), "tobool");
    }
    if (ty->isFloatingPointTy()) {
        return builder_->CreateFCmpONE(val, llvm::ConstantFP::get(ty, 0.0), "tobool");
    }
    if (ty->isPointerTy()) {
        return builder_->CreateIsNotNull(val, "tobool");
    }
    return nullptr;
}

llvm::Value* Codegen::coerceValue(llvm::Value* val, llvm::Type* targetTy) {
    if (!val || !targetTy) return val;
    llvm::Type* srcTy = val->getType();
    if (srcTy == targetTy) return val;

    if (targetTy->isVoidTy()) return nullptr;

    if (srcTy->isIntegerTy() && targetTy->isIntegerTy()) {
        if (targetTy->isIntegerTy(1)) return toConditionI1(val);
        return builder_->CreateSExtOrTrunc(val, targetTy, "intcast");
    }
    if (srcTy->isIntegerTy() && targetTy->isFloatingPointTy()) {
        return builder_->CreateSIToFP(val, targetTy, "sitofp");
    }
    if (srcTy->isFloatingPointTy() && targetTy->isIntegerTy()) {
        if (targetTy->isIntegerTy(1)) return toConditionI1(val);
        return builder_->CreateFPToSI(val, targetTy, "fptosi");
    }
    if (srcTy->isFloatingPointTy() && targetTy->isFloatingPointTy()) {
        if (targetTy->getPrimitiveSizeInBits() > srcTy->getPrimitiveSizeInBits()) {
            return builder_->CreateFPExt(val, targetTy, "fpext");
        }
        return builder_->CreateFPTrunc(val, targetTy, "fptrunc");
    }
    if (srcTy->isPointerTy() && targetTy->isPointerTy()) {
        return val; // opaque pointers are already `ptr`
    }
    return val;
}

// ------------------------------------------------------------
// Entry
// ------------------------------------------------------------
bool Codegen::generate(CompilationUnit& unit) {
    // First pass: declare class struct types & field indices
    for (auto& d : unit.declarations) {
        if (d->kind == DeclKind::Class) {
            auto* cls = static_cast<ClassDecl*>(d.get());
            std::vector<llvm::Type*> fieldTys;
            // Index 0: vtable pointer
            fieldTys.push_back(ptrTy());
            unsigned fieldIdx = 1;
            for (auto& m : cls->members) {
                if (m->kind == DeclKind::Field) {
                    auto* f = static_cast<FieldDecl*>(m.get());
                    fieldTys.push_back(toLLVMType(f->type));
                    classFieldIndices_[cls->name][f->name] = fieldIdx++;
                }
            }
            auto* st = llvm::StructType::create(*context_, fieldTys, cls->name);
            classTypes_[cls->name] = st;
        }
    }

    // Second pass: generate functions / classes / main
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

void Codegen::genFunction(FunctionDecl* fn, bool isMethod) {
    std::vector<llvm::Type*> paramTys;
    if (isMethod && currentClass_) {
        paramTys.push_back(ptrTy()); // `this`
    }
    for (auto& p : fn->params) {
        paramTys.push_back(toLLVMType(p.type));
    }
    auto* retTy = toLLVMType(fn->returnType);
    auto* fty = llvm::FunctionType::get(retTy, paramTys, false);

    std::string fullName = fn->name;
    if (currentClass_) fullName = currentClass_->name + "_" + fn->name;

    auto* llvmFn = llvm::Function::Create(fty, llvm::Function::ExternalLinkage, fullName, *module_);
    functions_[fullName] = llvmFn;

    unsigned idx = 0;
    if (isMethod && currentClass_) {
        auto argIt = llvmFn->arg_begin();
        argIt->setName("this");
        ++idx;
    }
    for (auto& arg : llvmFn->args()) {
        if (isMethod && currentClass_ && &arg == &*llvmFn->arg_begin()) continue;
        unsigned paramIdx = isMethod && currentClass_ ? idx - 1 : idx;
        if (paramIdx < fn->params.size()) {
            arg.setName(fn->params[paramIdx].name);
        }
        ++idx;
    }

    if (!fn->body) return; // declaration only / interface method

    auto* entry = llvm::BasicBlock::Create(*context_, "entry", llvmFn);
    builder_->SetInsertPoint(entry);
    currentFn_ = llvmFn;
    namedValues_.clear();

    idx = 0;
    for (auto& arg : llvmFn->args()) {
        std::string argName = arg.getName().str();
        if (argName == "this") {
            namedValues_["this"] = &arg;
        } else {
            auto* alloca = createEntryBlockAlloca(llvmFn, arg.getType(), argName);
            builder_->CreateStore(&arg, alloca);
            namedValues_[argName] = alloca;
        }
        ++idx;
    }

    genStmt(fn->body.get());

    // If current block has no terminator, emit a valid terminator matching retTy
    if (!builder_->GetInsertBlock()->getTerminator()) {
        if (retTy->isVoidTy()) {
            builder_->CreateRetVoid();
        } else {
            builder_->CreateRet(llvm::Constant::getNullValue(retTy));
        }
    }

    currentFn_ = nullptr;
}

void Codegen::genConstructor(ConstructorDecl* ctor, ClassDecl* cls) {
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

    auto* size = llvm::ConstantExpr::getSizeOf(stTy);
    size = llvm::ConstantExpr::getTruncOrBitCast(size, llvm::Type::getInt64Ty(*context_));
    auto* mem = builder_->CreateCall(mallocFn_, {size}, "obj");
    auto* obj = builder_->CreateBitCast(mem, ptrTy(), "this");
    namedValues_["this"] = obj;

    // Initialize default field values if present
    auto idxMapIt = classFieldIndices_.find(cls->name);
    if (idxMapIt != classFieldIndices_.end()) {
        for (auto& m : cls->members) {
            if (m->kind == DeclKind::Field) {
                auto* f = static_cast<FieldDecl*>(m.get());
                auto fIt = idxMapIt->second.find(f->name);
                if (fIt != idxMapIt->second.end()) {
                    llvm::Type* fTy = stTy->getElementType(fIt->second);
                    llvm::Value* initVal = f->initializer
                        ? coerceValue(genExpr(f->initializer.get()), fTy)
                        : llvm::Constant::getNullValue(fTy);
                    if (initVal) {
                        llvm::Value* gep = builder_->CreateStructGEP(stTy, obj, fIt->second, f->name + ".ptr");
                        builder_->CreateStore(initVal, gep);
                    }
                }
            }
        }
    }

    idx = 0;
    for (auto& arg : llvmFn->args()) {
        auto* alloca = createEntryBlockAlloca(llvmFn, arg.getType(), arg.getName().str());
        builder_->CreateStore(&arg, alloca);
        namedValues_[arg.getName().str()] = alloca;
        ++idx;
    }

    if (ctor->body) genStmt(ctor->body.get());

    if (!builder_->GetInsertBlock()->getTerminator()) {
        builder_->CreateRet(obj);
    }
    currentFn_ = nullptr;
}

void Codegen::genMain(FunctionDecl* mainFn) {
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
    if (!s || builder_->GetInsertBlock()->getTerminator()) return;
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
    for (auto& st : b->statements) {
        if (builder_->GetInsertBlock()->getTerminator()) break;
        genStmt(st.get());
    }
}

void Codegen::genVarDecl(VarDeclStmt* v) {
    llvm::Type* ty = toLLVMType(v->type);
    auto* alloca = createEntryBlockAlloca(currentFn_, ty, v->name);
    namedValues_[v->name] = alloca;

    if (v->initializer) {
        llvm::Value* init = genExpr(v->initializer.get());
        if (init) {
            init = coerceValue(init, ty);
            if (init) builder_->CreateStore(init, alloca);
            else builder_->CreateStore(llvm::Constant::getNullValue(ty), alloca);
        } else {
            builder_->CreateStore(llvm::Constant::getNullValue(ty), alloca);
        }
    } else {
        builder_->CreateStore(llvm::Constant::getNullValue(ty), alloca);
    }
}

void Codegen::genIf(IfStmt* i) {
    llvm::Value* cond = toConditionI1(genExpr(i->condition.get()));
    if (!cond) cond = llvm::ConstantInt::getFalse(*context_);

    auto* thenBB  = llvm::BasicBlock::Create(*context_, "then", currentFn_);
    auto* elseBB  = llvm::BasicBlock::Create(*context_, "else", currentFn_);
    auto* mergeBB = llvm::BasicBlock::Create(*context_, "ifcont", currentFn_);

    builder_->CreateCondBr(cond, thenBB, elseBB);

    builder_->SetInsertPoint(thenBB);
    genStmt(i->thenBranch.get());
    if (!builder_->GetInsertBlock()->getTerminator()) {
        builder_->CreateBr(mergeBB);
    }

    builder_->SetInsertPoint(elseBB);
    if (i->elseBranch) {
        genStmt(i->elseBranch.get());
    }
    if (!builder_->GetInsertBlock()->getTerminator()) {
        builder_->CreateBr(mergeBB);
    }

    builder_->SetInsertPoint(mergeBB);
}

void Codegen::genWhile(WhileStmt* w) {
    auto* condBB  = llvm::BasicBlock::Create(*context_, "while.cond", currentFn_);
    auto* bodyBB  = llvm::BasicBlock::Create(*context_, "while.body", currentFn_);
    auto* afterBB = llvm::BasicBlock::Create(*context_, "while.after", currentFn_);

    builder_->CreateBr(condBB);

    builder_->SetInsertPoint(condBB);
    llvm::Value* cond = toConditionI1(genExpr(w->condition.get()));
    if (!cond) cond = llvm::ConstantInt::getFalse(*context_);
    builder_->CreateCondBr(cond, bodyBB, afterBB);

    builder_->SetInsertPoint(bodyBB);
    genStmt(w->body.get());
    if (!builder_->GetInsertBlock()->getTerminator()) {
        builder_->CreateBr(condBB);
    }

    builder_->SetInsertPoint(afterBB);
}

void Codegen::genFor(ForStmt* f) {
    if (f->init) genStmt(f->init.get());

    auto* condBB  = llvm::BasicBlock::Create(*context_, "for.cond", currentFn_);
    auto* bodyBB  = llvm::BasicBlock::Create(*context_, "for.body", currentFn_);
    auto* incrBB  = llvm::BasicBlock::Create(*context_, "for.incr", currentFn_);
    auto* afterBB = llvm::BasicBlock::Create(*context_, "for.after", currentFn_);

    builder_->CreateBr(condBB);

    builder_->SetInsertPoint(condBB);
    if (f->condition) {
        llvm::Value* cond = toConditionI1(genExpr(f->condition.get()));
        if (!cond) cond = llvm::ConstantInt::getFalse(*context_);
        builder_->CreateCondBr(cond, bodyBB, afterBB);
    } else {
        builder_->CreateBr(bodyBB);
    }

    builder_->SetInsertPoint(bodyBB);
    genStmt(f->body.get());
    if (!builder_->GetInsertBlock()->getTerminator()) {
        builder_->CreateBr(incrBB);
    }

    builder_->SetInsertPoint(incrBB);
    if (f->increment) {
        genExpr(f->increment.get());
    }
    if (!builder_->GetInsertBlock()->getTerminator()) {
        builder_->CreateBr(condBB);
    }

    builder_->SetInsertPoint(afterBB);
}

void Codegen::genReturn(ReturnStmt* r) {
    llvm::Type* retTy = currentFn_->getReturnType();

    if (retTy->isVoidTy()) {
        if (r->value) genExpr(r->value.get());
        builder_->CreateRetVoid();
        return;
    }

    if (r->value) {
        llvm::Value* v = genExpr(r->value.get());
        if (v) {
            v = coerceValue(v, retTy);
            if (v && v->getType() == retTy) {
                builder_->CreateRet(v);
                return;
            }
        }
    }

    // Fallback: always return a value matching non-void retTy
    builder_->CreateRet(llvm::Constant::getNullValue(retTy));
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
            return llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(ptrTy()));
        }
        case ExprKind::ArrayLiteral: {
            auto* lit = static_cast<ArrayLiteralExpr*>(e);
            std::vector<llvm::Value*> elems;
            bool hasPtrElem = false;
            for (auto& el : lit->elements) {
                llvm::Value* v = genExpr(el.get());
                if (v) {
                    if (v->getType()->isPointerTy()) hasPtrElem = true;
                    elems.push_back(v);
                }
            }

            if (hasPtrElem) {
                auto* fn = module_->getFunction("nz_str_array_new");
                if (!fn) return llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(ptrTy()));
                llvm::Value* arr = builder_->CreateCall(fn, {}, "strarr");
                auto* push = module_->getFunction("nz_str_array_push");
                if (push) {
                    for (auto* v : elems) {
                        llvm::Value* sv = coerceValue(v, i8PtrTy());
                        if (sv) builder_->CreateCall(push, {arr, sv});
                    }
                }
                return arr;
            } else {
                auto* fn = module_->getFunction("nz_int_array_new");
                if (!fn) return llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(ptrTy()));
                llvm::Value* arr = builder_->CreateCall(fn, {}, "intarr");
                auto* push = module_->getFunction("nz_int_array_push");
                if (push) {
                    for (auto* v : elems) {
                        llvm::Value* iv = coerceValue(v, intTy());
                        if (iv) builder_->CreateCall(push, {arr, iv});
                    }
                }
                return arr;
            }
        }
        default:
            return nullptr;
    }
}

static std::vector<std::pair<bool, std::string>> splitInterpolation(const std::string& s) {
    std::vector<std::pair<bool, std::string>> parts;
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
            auto parts = splitInterpolation(lit->value);
            llvm::Value* result = nullptr;
            auto* concatFn   = module_->getFunction("nz_str_concat");
            auto* fromInt    = module_->getFunction("nz_str_from_int");
            auto* fromDouble = module_->getFunction("nz_str_from_double");
            auto* fromBool   = module_->getFunction("nz_str_from_bool");

            for (auto& [isExpr, text] : parts) {
                llvm::Value* piece = nullptr;
                if (!isExpr) {
                    piece = getOrCreateString(text);
                } else {
                    auto it = namedValues_.find(text);
                    if (it != namedValues_.end()) {
                        llvm::Type* loadTy = intTy();
                        if (auto* ai = llvm::dyn_cast<llvm::AllocaInst>(it->second)) {
                            loadTy = ai->getAllocatedType();
                        }
                        llvm::Value* loaded = it->second;
                        if (auto* ai = llvm::dyn_cast<llvm::AllocaInst>(it->second)) {
                            loaded = builder_->CreateLoad(loadTy, ai, text);
                        }
                        if (loadTy->isIntegerTy(1) && fromBool) {
                            piece = builder_->CreateCall(fromBool, {loaded});
                        } else if (loadTy->isIntegerTy() && fromInt) {
                            llvm::Value* iv = coerceValue(loaded, intTy());
                            piece = builder_->CreateCall(fromInt, {iv});
                        } else if (loadTy->isFloatingPointTy() && fromDouble) {
                            llvm::Value* dv = coerceValue(loaded, doubleTy());
                            piece = builder_->CreateCall(fromDouble, {dv});
                        } else if (loadTy->isPointerTy()) {
                            piece = loaded;
                        } else {
                            piece = getOrCreateString("?");
                        }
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
    if (auto* ai = llvm::dyn_cast<llvm::AllocaInst>(it->second)) {
        return builder_->CreateLoad(ai->getAllocatedType(), ai, id->name);
    }
    return it->second;
}

llvm::Value* Codegen::genBinary(BinaryExpr* b) {
    if (b->op == TokenType::AndAnd) {
        llvm::Value* lhsBool = toConditionI1(genExpr(b->left.get()));
        if (!lhsBool) lhsBool = llvm::ConstantInt::getFalse(*context_);

        llvm::BasicBlock* lhsBB   = builder_->GetInsertBlock();
        auto* rhsBB   = llvm::BasicBlock::Create(*context_, "and.rhs", currentFn_);
        auto* mergeBB = llvm::BasicBlock::Create(*context_, "and.merge", currentFn_);

        builder_->CreateCondBr(lhsBool, rhsBB, mergeBB);

        builder_->SetInsertPoint(rhsBB);
        llvm::Value* rhsBool = toConditionI1(genExpr(b->right.get()));
        if (!rhsBool) rhsBool = llvm::ConstantInt::getFalse(*context_);
        llvm::BasicBlock* rhsEndBB = builder_->GetInsertBlock();
        bool rhsBranchesToMerge = !rhsEndBB->getTerminator();
        if (rhsBranchesToMerge) {
            builder_->CreateBr(mergeBB);
        }

        builder_->SetInsertPoint(mergeBB);
        auto* phi = builder_->CreatePHI(boolTy(), 2, "and.phi");
        phi->addIncoming(llvm::ConstantInt::getFalse(*context_), lhsBB);
        if (rhsBranchesToMerge) {
            phi->addIncoming(rhsBool, rhsEndBB);
        }
        return phi;
    }

    if (b->op == TokenType::OrOr) {
        llvm::Value* lhsBool = toConditionI1(genExpr(b->left.get()));
        if (!lhsBool) lhsBool = llvm::ConstantInt::getFalse(*context_);

        llvm::BasicBlock* lhsBB   = builder_->GetInsertBlock();
        auto* rhsBB   = llvm::BasicBlock::Create(*context_, "or.rhs", currentFn_);
        auto* mergeBB = llvm::BasicBlock::Create(*context_, "or.merge", currentFn_);

        builder_->CreateCondBr(lhsBool, mergeBB, rhsBB);

        builder_->SetInsertPoint(rhsBB);
        llvm::Value* rhsBool = toConditionI1(genExpr(b->right.get()));
        if (!rhsBool) rhsBool = llvm::ConstantInt::getFalse(*context_);
        llvm::BasicBlock* rhsEndBB = builder_->GetInsertBlock();
        bool rhsBranchesToMerge = !rhsEndBB->getTerminator();
        if (rhsBranchesToMerge) {
            builder_->CreateBr(mergeBB);
        }

        builder_->SetInsertPoint(mergeBB);
        auto* phi = builder_->CreatePHI(boolTy(), 2, "or.phi");
        phi->addIncoming(llvm::ConstantInt::getTrue(*context_), lhsBB);
        if (rhsBranchesToMerge) {
            phi->addIncoming(rhsBool, rhsEndBB);
        }
        return phi;
    }

    llvm::Value* L = genExpr(b->left.get());
    llvm::Value* R = genExpr(b->right.get());
    if (!L || !R) return nullptr;

    if (L->getType() != R->getType()) {
        if (L->getType()->isFloatingPointTy() || R->getType()->isFloatingPointTy()) {
            if (!L->getType()->isFloatingPointTy() && L->getType()->isIntegerTy()) {
                L = builder_->CreateSIToFP(L, doubleTy(), "sitofp.l");
            }
            if (!R->getType()->isFloatingPointTy() && R->getType()->isIntegerTy()) {
                R = builder_->CreateSIToFP(R, doubleTy(), "sitofp.r");
            }
        } else if (L->getType()->isIntegerTy() && R->getType()->isIntegerTy()) {
            unsigned lw = L->getType()->getIntegerBitWidth();
            unsigned rw = R->getType()->getIntegerBitWidth();
            if (lw > rw) R = builder_->CreateSExtOrTrunc(R, L->getType(), "sext.r");
            else if (rw > lw) L = builder_->CreateSExtOrTrunc(L, R->getType(), "sext.l");
        }
    }

    const bool isFP = L->getType()->isFloatingPointTy();
    switch (b->op) {
        case TokenType::Plus:
            return isFP ? builder_->CreateFAdd(L, R, "fadd") : builder_->CreateAdd(L, R, "add");
        case TokenType::Minus:
            return isFP ? builder_->CreateFSub(L, R, "fsub") : builder_->CreateSub(L, R, "sub");
        case TokenType::Star:
            return isFP ? builder_->CreateFMul(L, R, "fmul") : builder_->CreateMul(L, R, "mul");
        case TokenType::Slash:
            return isFP ? builder_->CreateFDiv(L, R, "fdiv") : builder_->CreateSDiv(L, R, "div");
        case TokenType::EqEq:
            return isFP ? builder_->CreateFCmpOEQ(L, R, "feq") : builder_->CreateICmpEQ(L, R, "eq");
        case TokenType::NotEq:
            return isFP ? builder_->CreateFCmpONE(L, R, "fne") : builder_->CreateICmpNE(L, R, "ne");
        case TokenType::Lt:
            return isFP ? builder_->CreateFCmpOLT(L, R, "flt") : builder_->CreateICmpSLT(L, R, "lt");
        case TokenType::Le:
            return isFP ? builder_->CreateFCmpOLE(L, R, "fle") : builder_->CreateICmpSLE(L, R, "le");
        case TokenType::Gt:
            return isFP ? builder_->CreateFCmpOGT(L, R, "fgt") : builder_->CreateICmpSGT(L, R, "gt");
        case TokenType::Ge:
            return isFP ? builder_->CreateFCmpOGE(L, R, "fge") : builder_->CreateICmpSGE(L, R, "ge");
        default:
            return nullptr;
    }
}

llvm::Value* Codegen::genUnary(UnaryExpr* u) {
    llvm::Value* v = genExpr(u->operand.get());
    if (!v) return nullptr;
    switch (u->op) {
        case TokenType::Minus:
            return v->getType()->isFloatingPointTy()
                ? builder_->CreateFNeg(v, "fneg")
                : builder_->CreateNeg(v, "neg");
        case TokenType::Not: {
            llvm::Value* b = toConditionI1(v);
            if (!b) return nullptr;
            return builder_->CreateNot(b, "lnot");
        }
        default:
            return v;
    }
}

llvm::Value* Codegen::genAssign(AssignExpr* a) {
    llvm::Value* val = genExpr(a->value.get());
    if (!val) return nullptr;

    if (a->target->kind == ExprKind::Ident) {
        auto* id = static_cast<IdentExpr*>(a->target.get());
        auto it = namedValues_.find(id->name);
        if (it != namedValues_.end()) {
            if (auto* ai = llvm::dyn_cast<llvm::AllocaInst>(it->second)) {
                val = coerceValue(val, ai->getAllocatedType());
            }
            builder_->CreateStore(val, it->second);
            return val;
        }
    } else if (a->target->kind == ExprKind::Member && currentClass_) {
        auto* mem = static_cast<MemberExpr*>(a->target.get());
        llvm::Value* obj = genExpr(mem->object.get());
        auto stIt = classTypes_.find(currentClass_->name);
        auto fIt = classFieldIndices_.find(currentClass_->name);
        if (obj && stIt != classTypes_.end() && fIt != classFieldIndices_.end()) {
            auto idxIt = fIt->second.find(mem->member);
            if (idxIt != fIt->second.end()) {
                llvm::Type* fTy = stIt->second->getElementType(idxIt->second);
                llvm::Value* coerced = coerceValue(val, fTy);
                llvm::Value* gep = builder_->CreateStructGEP(stIt->second, obj, idxIt->second, mem->member + ".ptr");
                builder_->CreateStore(coerced, gep);
                return coerced;
            }
        }
    }
    return val;
}

llvm::Value* Codegen::genCall(CallExpr* c) {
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
            } else if (first->getType()->isIntegerTy(1)) {
                auto* fn = module_->getFunction("nz_str_from_bool");
                auto* wfn = module_->getFunction("nz_write");
                if (fn && wfn) {
                    llvm::Value* s = builder_->CreateCall(fn, {first});
                    return builder_->CreateCall(wfn, {s});
                }
            } else if (first->getType()->isIntegerTy()) {
                llvm::Value* iv = coerceValue(first, intTy());
                auto* fn = module_->getFunction("nz_write_int");
                if (fn) return builder_->CreateCall(fn, {iv});
                auto* fmt = getOrCreateString("%d\n");
                return builder_->CreateCall(printfFn_, {fmt, iv});
            } else if (first->getType()->isFloatingPointTy()) {
                llvm::Value* dv = coerceValue(first, doubleTy());
                auto* fn = module_->getFunction("nz_str_from_double");
                auto* wfn = module_->getFunction("nz_write");
                if (fn && wfn) {
                    llvm::Value* s = builder_->CreateCall(fn, {dv});
                    return builder_->CreateCall(wfn, {s});
                }
            }
            return nullptr;
        }
    }

    if (c->callee->kind == ExprKind::Member) {
        auto* mem = static_cast<MemberExpr*>(c->callee.get());
        llvm::Value* obj = genExpr(mem->object.get());
        std::string method = mem->member;

        if (method == "push" && c->args.size() >= 1) {
            llvm::Value* val = genExpr(c->args[0].get());
            if (val && val->getType()->isPointerTy()) {
                auto* fn = module_->getFunction("nz_str_array_push");
                if (fn && obj) return builder_->CreateCall(fn, {obj, val});
            } else if (val) {
                auto* fn = module_->getFunction("nz_int_array_push");
                if (fn && obj) {
                    llvm::Value* iv = coerceValue(val, intTy());
                    return builder_->CreateCall(fn, {obj, iv});
                }
            }
        }
        if (method == "length") {
            auto* fn = module_->getFunction("nz_int_array_length");
            if (fn && obj) return builder_->CreateCall(fn, {obj});
        }
        if (method == "isEmpty") {
            auto* fn = module_->getFunction("nz_int_array_is_empty");
            if (fn && obj) return builder_->CreateCall(fn, {obj});
        }

        // Try matching a generated ClassName_methodName function
        if (obj) {
            for (auto& [clsName, _] : classTypes_) {
                auto fIt = functions_.find(clsName + "_" + method);
                if (fIt != functions_.end()) {
                    llvm::Function* targetFn = fIt->second;
                    std::vector<llvm::Value*> args;
                    args.push_back(obj);
                    for (size_t i = 0; i < c->args.size(); ++i) {
                        llvm::Value* av = genExpr(c->args[i].get());
                        if (av && (i + 1) < targetFn->arg_size()) {
                            auto argIt = targetFn->arg_begin();
                            std::advance(argIt, i + 1);
                            av = coerceValue(av, argIt->getType());
                        }
                        if (av) args.push_back(av);
                    }
                    if (args.size() == targetFn->arg_size()) {
                        return builder_->CreateCall(targetFn, args);
                    }
                }
            }
        }

        return obj ? obj : llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(ptrTy()));
    }

    llvm::Value* callee = genExpr(c->callee.get());
    if (!callee) return nullptr;
    std::vector<llvm::Value*> args;
    for (auto& a : c->args) {
        llvm::Value* v = genExpr(a.get());
        if (v) args.push_back(v);
    }
    if (auto* f = llvm::dyn_cast<llvm::Function>(callee)) {
        for (size_t i = 0; i < args.size() && i < f->arg_size(); ++i) {
            auto argIt = f->arg_begin();
            std::advance(argIt, i);
            args[i] = coerceValue(args[i], argIt->getType());
        }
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

    if (currentClass_) {
        auto stIt = classTypes_.find(currentClass_->name);
        auto fIt = classFieldIndices_.find(currentClass_->name);
        if (stIt != classTypes_.end() && fIt != classFieldIndices_.end()) {
            auto idxIt = fIt->second.find(m->member);
            if (idxIt != fIt->second.end()) {
                llvm::Type* fTy = stIt->second->getElementType(idxIt->second);
                llvm::Value* gep = builder_->CreateStructGEP(stIt->second, obj, idxIt->second, m->member + ".ptr");
                return builder_->CreateLoad(fTy, gep, m->member);
            }
        }
    }
    return obj;
}

llvm::Value* Codegen::genNew(NewExpr* n) {
    std::string ctorName = n->typeName + "_ctor";
    auto it = functions_.find(ctorName);
    if (it == functions_.end()) {
        auto stIt = classTypes_.find(n->typeName);
        llvm::Value* size = (stIt != classTypes_.end())
            ? llvm::ConstantExpr::getTruncOrBitCast(llvm::ConstantExpr::getSizeOf(stIt->second), llvm::Type::getInt64Ty(*context_))
            : llvm::ConstantInt::get(llvm::Type::getInt64Ty(*context_), 32);
        return builder_->CreateCall(mallocFn_, {size}, "newobj");
    }
    std::vector<llvm::Value*> args;
    llvm::Function* ctorFn = it->second;
    for (size_t i = 0; i < n->args.size(); ++i) {
        llvm::Value* v = genExpr(n->args[i].get());
        if (v && i < ctorFn->arg_size()) {
            auto argIt = ctorFn->arg_begin();
            std::advance(argIt, i);
            v = coerceValue(v, argIt->getType());
        }
        if (v) args.push_back(v);
    }
    return builder_->CreateCall(ctorFn, args, "newobj");
}

llvm::Value* Codegen::genTernary(TernaryExpr* t) {
    llvm::Value* cond = toConditionI1(genExpr(t->cond.get()));
    if (!cond) cond = llvm::ConstantInt::getFalse(*context_);

    auto* thenBB  = llvm::BasicBlock::Create(*context_, "tern.then", currentFn_);
    auto* elseBB  = llvm::BasicBlock::Create(*context_, "tern.else", currentFn_);
    auto* mergeBB = llvm::BasicBlock::Create(*context_, "tern.merge", currentFn_);

    builder_->CreateCondBr(cond, thenBB, elseBB);

    builder_->SetInsertPoint(thenBB);
    llvm::Value* thenV = genExpr(t->thenExpr.get());
    llvm::BasicBlock* thenEndBB = builder_->GetInsertBlock();
    bool thenBranchesToMerge = !thenEndBB->getTerminator();
    if (thenBranchesToMerge) {
        builder_->CreateBr(mergeBB);
    }

    builder_->SetInsertPoint(elseBB);
    llvm::Value* elseV = genExpr(t->elseExpr.get());
    llvm::BasicBlock* elseEndBB = builder_->GetInsertBlock();
    bool elseBranchesToMerge = !elseEndBB->getTerminator();
    if (elseBranchesToMerge) {
        builder_->CreateBr(mergeBB);
    }

    builder_->SetInsertPoint(mergeBB);
    if (!thenBranchesToMerge && !elseBranchesToMerge) {
        builder_->CreateUnreachable();
        return nullptr;
    }

    llvm::Type* phiTy = nullptr;
    if (thenBranchesToMerge && thenV) phiTy = thenV->getType();
    if (elseBranchesToMerge && elseV) {
        if (!phiTy) {
            phiTy = elseV->getType();
        } else if (phiTy != elseV->getType()) {
            if (phiTy->isFloatingPointTy() || elseV->getType()->isFloatingPointTy()) {
                phiTy = doubleTy();
            } else if (phiTy->isIntegerTy() && elseV->getType()->isIntegerTy()) {
                phiTy = (phiTy->getIntegerBitWidth() >= elseV->getType()->getIntegerBitWidth())
                    ? phiTy : elseV->getType();
            }
        }
    }

    if (!phiTy) return nullptr;

    if (thenBranchesToMerge && thenV && thenV->getType() != phiTy) {
        builder_->SetInsertPoint(thenEndBB->getTerminator());
        thenV = coerceValue(thenV, phiTy);
    }
    if (elseBranchesToMerge && elseV && elseV->getType() != phiTy) {
        builder_->SetInsertPoint(elseEndBB->getTerminator());
        elseV = coerceValue(elseV, phiTy);
    }

    builder_->SetInsertPoint(mergeBB);
    auto* phi = builder_->CreatePHI(phiTy, 2, "tern.phi");
    if (thenBranchesToMerge && thenV) phi->addIncoming(thenV, thenEndBB);
    if (elseBranchesToMerge && elseV) phi->addIncoming(elseV, elseEndBB);
    return phi;
}

// ------------------------------------------------------------
// Emit
// ------------------------------------------------------------
bool Codegen::emitIR(const std::string& filename) {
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

    const std::string triple = targetTriple_.empty()
        ? llvm::sys::getDefaultTargetTriple()
        : targetTriple_;
    module_->setTargetTriple(triple);

    std::string err;
    auto* target = llvm::TargetRegistry::lookupTarget(triple, err);
    if (!target) {
        std::cerr << err << "\n";
        return false;
    }

    auto* tm = target->createTargetMachine(triple, "generic", "", llvm::TargetOptions{}, std::nullopt);
    module_->setDataLayout(tm->createDataLayout());

    std::error_code ec;
    llvm::raw_fd_ostream dest(filename, ec, llvm::sys::fs::OF_None);
    if (ec) {
        std::cerr << "Cannot open " << filename << ": " << ec.message() << "\n";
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