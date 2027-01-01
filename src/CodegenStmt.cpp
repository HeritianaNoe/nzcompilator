#include <llvm/Support/Path.h>
#include "Diagnostics.hpp"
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
#include <llvm/TargetParser/Triple.h>
#include <llvm/IR/LegacyPassManager.h>
#include "IntLiteral.hpp"
#include <iostream>
#include <functional>
#include <algorithm>
#include <system_error>
#include <set>

namespace nz {

// This function's copy of nz_location_slot(), requested once on entry.
llvm::Value* Codegen::locationSlot(llvm::Function& fn) {
    llvm::FunctionCallee get = module_->getOrInsertFunction(
        "nz_location_slot", llvm::FunctionType::get(ptrTy(), {}, false));
    for (llvm::Instruction& in : fn.getEntryBlock())
        if (auto* call = llvm::dyn_cast<llvm::CallInst>(&in))
            if (call->getCalledFunction() == get.getCallee()) return call;
    llvm::IRBuilder<> b(&fn.getEntryBlock(), fn.getEntryBlock().begin());
    return b.CreateCall(get, {}, "loc.slot");
}

void Codegen::markLocation(const Token& at) {
    if (at.file <= 0) return;
    // Inside the standard library the user's own line is the useful one: leave it in place.
    const std::string path = Diagnostics::fileName(at.file);
    // (sub-packages too: lib/nz/collections/map.nz, lib/nz/system/regex.nz, ...)
    for (llvm::StringRef dir = llvm::sys::path::parent_path(path); !dir.empty();
         dir = llvm::sys::path::parent_path(dir))
        if (llvm::sys::path::filename(dir) == "nz" &&
            llvm::sys::path::filename(llvm::sys::path::parent_path(dir)) == "lib") return;
    llvm::Value* text = getOrCreateString(path + ":" + std::to_string(at.line));
    builder_->CreateStore(text, locationSlot(*currentFn_));
}

void Codegen::restoreLocationOnReturn() {
    llvm::Function* get = module_->getFunction("nz_location_slot");
    if (!get) return;
    for (llvm::Function& fn : *module_) {
        if (fn.isDeclaration()) continue;
        llvm::CallInst* slot = nullptr;
        std::vector<llvm::ReturnInst*> returns;
        for (llvm::BasicBlock& bb : fn)
            for (llvm::Instruction& in : bb) {
                if (auto* call = llvm::dyn_cast<llvm::CallInst>(&in))
                    if (call->getCalledFunction() == get) slot = call;
                if (auto* r = llvm::dyn_cast<llvm::ReturnInst>(&in)) returns.push_back(r);
            }
        if (!slot) continue;
        llvm::IRBuilder<> b(slot->getNextNode());
        llvm::Value* saved = b.CreateLoad(llvm::PointerType::getUnqual(*context_), slot, "caller.loc");
        for (llvm::ReturnInst* r : returns) {
            b.SetInsertPoint(r);
            b.CreateStore(saved, slot);
        }
    }
}

void Codegen::genStmt(Stmt* s) {
    if (!s || builder_->GetInsertBlock()->getTerminator()) return;
    if (s->kind != StmtKind::Block) markLocation(s->location);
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
        case StmtKind::DoWhile: genDoWhile(static_cast<DoWhileStmt*>(s)); break;
        case StmtKind::For:     genFor(static_cast<ForStmt*>(s)); break;
        case StmtKind::Switch:  genSwitch(static_cast<SwitchStmt*>(s)); break;
        case StmtKind::Return:  genReturn(static_cast<ReturnStmt*>(s)); break;
        case StmtKind::Break:   genBreak(static_cast<BreakStmt*>(s)); break;
        case StmtKind::Continue:genContinue(static_cast<ContinueStmt*>(s)); break;
        case StmtKind::Try:     genTry(static_cast<TryStmt*>(s)); break;
        case StmtKind::Throw:   genThrow(static_cast<ThrowStmt*>(s)); break;
        case StmtKind::GlobalInit: genGlobalInit(static_cast<GlobalInitStmt*>(s)->var); break;
        default: break;
    }
}

void Codegen::genBlock(BlockStmt* b) {
    auto savedValues = namedValues_;
    auto savedTypes = localTypes_;
    for (auto& st : b->statements) {
        if (builder_->GetInsertBlock()->getTerminator()) break;
        genStmt(st.get());
    }
    namedValues_ = std::move(savedValues);
    localTypes_ = std::move(savedTypes);
}

void Codegen::genVarDecl(VarDeclStmt* v) {
    Type type = v->type;
    auto genInit = [&](llvm::Value*& init) {
        init = nullptr;
        if (v->initializer && v->initializer->kind == ExprKind::ArrayLiteral) {
            auto* lit = static_cast<ArrayLiteralExpr*>(v->initializer.get());
            if (type.kind == TypeKind::Unknown) {
                type = Type(TypeKind::Array);
                type.element = std::make_shared<Type>(
                    lit->elements.empty() ? Type(TypeKind::Int) : typeOf(lit->elements[0].get()));
            }
            init = genArrayLiteral(lit, type.element ? elemKindOf(*type.element) : -1, type.element.get());
        } else if (v->initializer) {
            if (type.kind == TypeKind::Unknown) type = typeOf(v->initializer.get());
            init = genExpr(v->initializer.get());
        }
    };

    if (v->isStatic) {
        // One variable shared by every call: a private global. Without initializer it starts at
        // 0 / 0.0 / false / ""; an initializer runs once, the first time the declaration is reached.
        if (type.kind == TypeKind::Unknown && v->initializer) type = typeOf(v->initializer.get());
        llvm::Type* sty = toLLVMType(type);
        static int staticCounter = 0;
        const std::string gname = "nzs." + currentFn_->getName().str() + "." + v->name + "." + std::to_string(staticCounter++);
        auto* gv = new llvm::GlobalVariable(*module_, sty, false, llvm::GlobalValue::InternalLinkage,
                                            defaultOf(type, sty), gname);
        if (v->initializer) {
            auto* i1 = llvm::Type::getInt1Ty(*context_);
            auto* flag = new llvm::GlobalVariable(*module_, i1, false, llvm::GlobalValue::InternalLinkage,
                                                  llvm::ConstantInt::getFalse(*context_), gname + ".done");
            auto* initBB = llvm::BasicBlock::Create(*context_, "static.init", currentFn_);
            auto* contBB = llvm::BasicBlock::Create(*context_, "static.cont", currentFn_);
            builder_->CreateCondBr(builder_->CreateLoad(i1, flag), contBB, initBB);
            builder_->SetInsertPoint(initBB);
            llvm::Value* init = nullptr;
            genInit(init);
            if (init) builder_->CreateStore(coerceValue(init, sty), gv);
            builder_->CreateStore(llvm::ConstantInt::getTrue(*context_), flag);
            builder_->CreateBr(contBB);
            builder_->SetInsertPoint(contBB);
        }
        namedValues_[v->name] = gv;
        localTypes_[v->name] = type;
        return;
    }

    llvm::Value* init = nullptr;
    genInit(init);
    llvm::Type* ty = (type.kind == TypeKind::Unknown && init) ? init->getType() : toLLVMType(type);
    auto* alloca = createEntryBlockAlloca(currentFn_, ty, v->name);
    if (init) {
        builder_->CreateStore(coerceValue(init, ty), alloca);
    } else if (type.kind == TypeKind::Int || type.kind == TypeKind::Double || type.kind == TypeKind::Bool) {
        // local int / double / bool without initializer: unspecified value (garbage), exactly like C.
        // Nothing is stored: it is neither 0 nor null.
    } else {
        builder_->CreateStore(defaultOf(type, ty), alloca);   // string "" ; objects and arrays null
    }
    namedValues_[v->name] = alloca;
    localTypes_[v->name] = type;
}

void Codegen::genDoWhile(DoWhileStmt* w) {
    auto* bodyBB  = llvm::BasicBlock::Create(*context_, "do.body", currentFn_);
    auto* condBB  = llvm::BasicBlock::Create(*context_, "do.cond", currentFn_);
    auto* afterBB = llvm::BasicBlock::Create(*context_, "do.after", currentFn_);

    loopStack_.push_back({condBB, afterBB, tryDepth()});
    breakStack_.push_back({afterBB, tryDepth()});

    builder_->CreateBr(bodyBB);
    builder_->SetInsertPoint(bodyBB);
    genStmt(w->body.get());
    if (!builder_->GetInsertBlock()->getTerminator()) builder_->CreateBr(condBB);

    builder_->SetInsertPoint(condBB);
    markLocation(w->location);
    llvm::Value* cond = toConditionI1(genExpr(w->condition.get()));
    if (!cond) cond = llvm::ConstantInt::getFalse(*context_);
    builder_->CreateCondBr(cond, bodyBB, afterBB);

    builder_->SetInsertPoint(afterBB);
    loopStack_.pop_back();
    breakStack_.pop_back();
}

void Codegen::genSwitch(SwitchStmt* sw) {
    llvm::Value* cond = genExpr(sw->condition.get());
    auto* endBB = llvm::BasicBlock::Create(*context_, "switch.end", currentFn_);
    breakStack_.push_back({endBB, tryDepth()});

    std::vector<llvm::BasicBlock*> bodies;
    int defaultIdx = -1;
    for (size_t i = 0; i < sw->cases.size(); ++i) {
        bodies.push_back(llvm::BasicBlock::Create(*context_, "case.body", currentFn_));
        if (!sw->cases[i].value) defaultIdx = static_cast<int>(i);
    }
    for (size_t i = 0; i < sw->cases.size(); ++i) {
        if (!sw->cases[i].value) continue;
        auto* nextBB = llvm::BasicBlock::Create(*context_, "case.next", currentFn_);
        llvm::Value* v = genExpr(sw->cases[i].value.get());
        llvm::Value* eq = nullptr;
        if (cond && v && typeOf(sw->condition.get()).kind == TypeKind::String)
            eq = callRuntime(module_->getFunction("nz_str_equals"), {cond, v});
        else if (cond && v)
            eq = toConditionI1(emitBinaryOp(TokenType::EqEq, cond, v));
        if (!eq) eq = llvm::ConstantInt::getFalse(*context_);
        builder_->CreateCondBr(eq, bodies[i], nextBB);
        builder_->SetInsertPoint(nextBB);
    }
    builder_->CreateBr(defaultIdx >= 0 ? bodies[defaultIdx] : endBB);

    for (size_t i = 0; i < sw->cases.size(); ++i) {
        builder_->SetInsertPoint(bodies[i]);
        for (auto& st : sw->cases[i].body) {
            if (builder_->GetInsertBlock()->getTerminator()) break;
            genStmt(st.get());
        }
        if (!builder_->GetInsertBlock()->getTerminator()) builder_->CreateBr(endBB);
    }
    builder_->SetInsertPoint(endBB);
    breakStack_.pop_back();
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

    loopStack_.push_back({condBB, afterBB, tryDepth()});
    breakStack_.push_back({afterBB, tryDepth()});

    builder_->CreateBr(condBB);

    builder_->SetInsertPoint(condBB);
    markLocation(w->location);
    llvm::Value* cond = toConditionI1(genExpr(w->condition.get()));
    if (!cond) cond = llvm::ConstantInt::getFalse(*context_);
    builder_->CreateCondBr(cond, bodyBB, afterBB);

    builder_->SetInsertPoint(bodyBB);
    genStmt(w->body.get());
    if (!builder_->GetInsertBlock()->getTerminator()) {
        builder_->CreateBr(condBB);
    }

    builder_->SetInsertPoint(afterBB);
    loopStack_.pop_back();
    breakStack_.pop_back();
}

void Codegen::genFor(ForStmt* f) {
    if (f->init) genStmt(f->init.get());

    auto* condBB  = llvm::BasicBlock::Create(*context_, "for.cond", currentFn_);
    auto* bodyBB  = llvm::BasicBlock::Create(*context_, "for.body", currentFn_);
    auto* incrBB  = llvm::BasicBlock::Create(*context_, "for.incr", currentFn_);
    auto* afterBB = llvm::BasicBlock::Create(*context_, "for.after", currentFn_);

    loopStack_.push_back({incrBB, afterBB, tryDepth()});
    breakStack_.push_back({afterBB, tryDepth()});

    builder_->CreateBr(condBB);

    builder_->SetInsertPoint(condBB);
    markLocation(f->location);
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
    loopStack_.pop_back();
    breakStack_.pop_back();
}

// Leaves every try frame above `targetDepth` (innermost first): pops the runtime frame and inlines the
// finally body of the statements that have one. The finally body is generated with the frame stack cut
// back to the statement that owns it, so a return / break inside a finally does not run it twice.
void Codegen::unwindTryTo(int targetDepth) {
    for (int i = tryDepth() - 1; i >= targetDepth; --i) {
        callRuntime(module_->getFunction("nz_try_end"), {});
        Stmt* fin = tryStack_[static_cast<size_t>(i)];
        if (!fin) continue;
        std::vector<Stmt*> saved(tryStack_.begin() + i, tryStack_.end());
        tryStack_.resize(static_cast<size_t>(i));
        genStmt(fin);
        tryStack_.insert(tryStack_.end(), saved.begin(), saved.end());
        if (builder_->GetInsertBlock()->getTerminator()) {
            // the finally body itself returned / threw / jumped: what follows is unreachable
            builder_->SetInsertPoint(llvm::BasicBlock::Create(*context_, "finally.dead", currentFn_));
        }
    }
}

void Codegen::genReturn(ReturnStmt* r) {
    llvm::Type* retTy = currentFn_->getReturnType();
    llvm::Value* v = r->value ? genExpr(r->value.get()) : nullptr;
    unwindTryTo(0);
    if (currentFn_->getName() == "main") {
        // C main always returns i32: `return;` at the top level of main.nz ends the program with code 0
        // (another code: exit(code)). Running threads are waited for first.
        rt("nz_main_finish", {});
        builder_->CreateRet(llvm::ConstantInt::get(llvm::Type::getInt32Ty(*context_), 0));
        return;
    }
    if (retTy->isVoidTy()) {
        builder_->CreateRetVoid();
        return;
    }
    if (v) v = coerceValue(v, retTy);
    builder_->CreateRet(v && v->getType() == retTy ? v : zeroOf(retTy));
}

void Codegen::genBreak(BreakStmt* /*b*/) {
    if (breakStack_.empty()) return;
    unwindTryTo(breakStack_.back().tryDepth);
    builder_->CreateBr(breakStack_.back().breakBB);
}

void Codegen::genContinue(ContinueStmt* /*c*/) {
    if (loopStack_.empty()) return;
    unwindTryTo(loopStack_.back().tryDepth);
    builder_->CreateBr(loopStack_.back().continueBB);
}

// Pushes a runtime try frame and runs setjmp: 0 -> bodyBB, non-zero (an exception was thrown) -> catchBB.
void Codegen::emitTryEnter(llvm::BasicBlock* bodyBB, llvm::BasicBlock* catchBB) {
    const std::string triple = targetTriple_.empty() ? llvm::sys::getDefaultTargetTriple() : targetTriple_;
    const bool windows = llvm::Triple(triple).isOSWindows();
    std::vector<llvm::Type*> params{ptrTy()};
    if (windows) params.push_back(ptrTy());
    const char* setjmpName = llvm::Triple(triple).isWindowsGNUEnvironment() ? "__intrinsic_setjmpex" : "_setjmp";
    llvm::FunctionCallee setjmpFn = module_->getOrInsertFunction(
        setjmpName, llvm::FunctionType::get(llvm::Type::getInt32Ty(*context_), params, false));
    llvm::cast<llvm::Function>(setjmpFn.getCallee())->addFnAttr(llvm::Attribute::ReturnsTwice);
    currentFn_->addFnAttr(llvm::Attribute::NoInline);
    currentFn_->addFnAttr(llvm::Attribute::OptimizeNone);

    std::vector<llvm::Value*> args{callRuntime(module_->getFunction("nz_try_push"), {}, "jmpbuf")};
    if (windows) args.push_back(llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(ptrTy())));
    llvm::CallInst* code = builder_->CreateCall(setjmpFn, args, "trycode");
    code->addFnAttr(llvm::Attribute::ReturnsTwice);
    llvm::Value* isTry = builder_->CreateICmpEQ(code, llvm::ConstantInt::get(code->getType(), 0), "istry");
    builder_->CreateCondBr(isTry, bodyBB, catchBB);
}

// try { body } catch (Kind e) { handler }   -- the part of a try statement without its finally.
// Falls through to coreAfterBB (left as the insertion point) when the body or the handler ends normally.
void Codegen::genTryCatch(TryStmt* t, llvm::BasicBlock* coreAfterBB) {
    auto* tryBB   = llvm::BasicBlock::Create(*context_, "try.body", currentFn_);
    auto* catchBB = llvm::BasicBlock::Create(*context_, "try.catch", currentFn_);
    emitTryEnter(tryBB, catchBB);

    builder_->SetInsertPoint(tryBB);
    tryStack_.push_back(nullptr);
    genStmt(t->body.get());
    tryStack_.pop_back();
    if (!builder_->GetInsertBlock()->getTerminator()) {
        callRuntime(module_->getFunction("nz_try_end"), {});
        builder_->CreateBr(coreAfterBB);
    }

    builder_->SetInsertPoint(catchBB);
    llvm::Value* msg  = callRuntime(module_->getFunction("nz_caught_message"), {}, "exmsg");
    llvm::Value* kind = callRuntime(module_->getFunction("nz_caught_kind"), {}, "exkind");
    llvm::AllocaInst* slot     = createEntryBlockAlloca(currentFn_, i8PtrTy(), t->catchName);
    llvm::AllocaInst* kindSlot = createEntryBlockAlloca(currentFn_, i8PtrTy(), t->catchName + "$kind");
    builder_->CreateStore(msg, slot);
    builder_->CreateStore(kind, kindSlot);
    // the frame is popped before the handler runs: an exception thrown inside the handler goes outward
    callRuntime(module_->getFunction("nz_try_end"), {});
    if (!t->catchKind.empty()) {
        // catch (SomeException e): any other kind keeps travelling to the next enclosing try
        llvm::Value* matches = callRuntime(module_->getFunction("nz_exception_matches"),
                                                    {kind, getOrCreateString(t->catchKind)}, "exmatch");
        auto* handleBB  = llvm::BasicBlock::Create(*context_, "catch.handle", currentFn_);
        auto* rethrowBB = llvm::BasicBlock::Create(*context_, "catch.rethrow", currentFn_);
        builder_->CreateCondBr(matches, handleBB, rethrowBB);
        builder_->SetInsertPoint(rethrowBB);
        callRuntime(module_->getFunction("nz_throw_kind"), {kind, msg});
        builder_->CreateUnreachable();
        builder_->SetInsertPoint(handleBB);
    }
    // the catch variable is local to the handler: it must not keep hiding a same-named variable afterwards
    const auto outerValues = namedValues_;
    const auto outerTypes = localTypes_;
    namedValues_[t->catchName] = slot;
    namedValues_[t->catchName + "$kind"] = kindSlot;
    localTypes_[t->catchName] = Type(TypeKind::String);
    genStmt(t->catchBody.get());
    namedValues_ = outerValues;
    localTypes_ = outerTypes;
    if (!builder_->GetInsertBlock()->getTerminator()) {
        builder_->CreateBr(coreAfterBB);
    }
    builder_->SetInsertPoint(coreAfterBB);
}

// try { ... } [catch (Kind e) { ... }] [finally { ... }]
//
// With a finally clause an extra runtime frame guards the whole statement. The finally body is
// generated once per way out: normal end, uncaught exception (then the exception is thrown again),
// and every return / break / continue that crosses the statement (see unwindTryTo).
void Codegen::genTry(TryStmt* t) {
    auto* afterBB = llvm::BasicBlock::Create(*context_, "try.after", currentFn_);
    Stmt* fin = t->finallyBody.get();

    llvm::BasicBlock* finCatchBB = nullptr;
    if (fin) {
        auto* finBodyBB = llvm::BasicBlock::Create(*context_, "finally.body", currentFn_);
        finCatchBB = llvm::BasicBlock::Create(*context_, "finally.catch", currentFn_);
        emitTryEnter(finBodyBB, finCatchBB);
        builder_->SetInsertPoint(finBodyBB);
        tryStack_.push_back(fin);
    }

    if (t->catchBody) {
        auto* coreAfterBB = llvm::BasicBlock::Create(*context_, "try.core.after", currentFn_);
        genTryCatch(t, coreAfterBB);
    } else {
        genStmt(t->body.get());
    }

    if (!fin) {
        if (!builder_->GetInsertBlock()->getTerminator()) builder_->CreateBr(afterBB);
        builder_->SetInsertPoint(afterBB);
        return;
    }

    tryStack_.pop_back();
    if (!builder_->GetInsertBlock()->getTerminator()) {
        callRuntime(module_->getFunction("nz_try_end"), {});     // normal end: pop the finally frame
        genStmt(fin);
        if (!builder_->GetInsertBlock()->getTerminator()) builder_->CreateBr(afterBB);
    }

    // an exception that nobody caught: run the finally body, then throw it again
    builder_->SetInsertPoint(finCatchBB);
    llvm::AllocaInst* msgSlot  = createEntryBlockAlloca(currentFn_, i8PtrTy(), "finally.msg");
    llvm::AllocaInst* kindSlot = createEntryBlockAlloca(currentFn_, i8PtrTy(), "finally.kind");
    builder_->CreateStore(callRuntime(module_->getFunction("nz_caught_message"), {}, "pendmsg"), msgSlot);
    builder_->CreateStore(callRuntime(module_->getFunction("nz_caught_kind"), {}, "pendkind"), kindSlot);
    callRuntime(module_->getFunction("nz_try_end"), {});
    llvm::Value* thrownAt = builder_->CreateLoad(ptrTy(), locationSlot(*currentFn_), "pend.loc");
    llvm::AllocaInst* locSlot = createEntryBlockAlloca(currentFn_, ptrTy(), "finally.loc");
    builder_->CreateStore(thrownAt, locSlot);
    genStmt(fin);
    if (!builder_->GetInsertBlock()->getTerminator()) {
        builder_->CreateStore(builder_->CreateLoad(ptrTy(), locSlot), locationSlot(*currentFn_));
        llvm::Value* m = builder_->CreateLoad(i8PtrTy(), msgSlot);
        llvm::Value* k = builder_->CreateLoad(i8PtrTy(), kindSlot);
        callRuntime(module_->getFunction("nz_throw_kind"), {k, m});
        builder_->CreateUnreachable();
    }
    builder_->SetInsertPoint(afterBB);
}

void Codegen::genThrow(ThrowStmt* t) {
    llvm::Value* msg = nullptr;
    if (t->value) {
        llvm::Value* v = genExpr(t->value.get());
        if (v) {
            llvm::Type* ty = v->getType();
            if (ty->isPointerTy()) {
                msg = v;
            } else if (isBoolTy(ty)) {
                msg = toStringValue(v);
            } else if (ty->isIntegerTy()) {
                msg = callRuntime(module_->getFunction("nz_str_from_int"),
                                           {coerceValue(v, intTy())});
            } else if (ty->isFloatingPointTy()) {
                msg = callRuntime(module_->getFunction("nz_str_from_double"),
                                           {coerceValue(v, doubleTy())});
            } else {
                msg = getOrCreateString("(exception)");
            }
        }
    }
    if (!msg) msg = getOrCreateString("(exception)");
    callRuntime(module_->getFunction("nz_throw"), {msg});
    builder_->CreateUnreachable();
}

int Codegen::builtinBase(MemberExpr* m) {
    if (m->object->kind != ExprKind::Ident || static_cast<IdentExpr*>(m->object.get())->name != "Base" ||
        namedValues_.count("Base") || findClass("Base"))
        return 0;
    if (m->member == "Bin") return 2;
    if (m->member == "Oct") return 8;
    if (m->member == "Dec") return 10;
    if (m->member == "Hex") return 16;
    return 0;
}

FieldDecl* Codegen::staticConst(MemberExpr* m) {
    if (m->object->kind != ExprKind::Ident) return nullptr;
    const std::string& cls = static_cast<IdentExpr*>(m->object.get())->name;
    if (namedValues_.count(cls)) return nullptr;
    ClassInfo* ci = findClass(cls);
    if (!ci) return nullptr;
    for (auto& d : *ci->members) {
        if (d->kind != DeclKind::Field) continue;
        auto* f = static_cast<FieldDecl*>(d.get());
        if (f->name == m->member && f->isStatic && f->isConst && f->initializer) return f;
    }
    return nullptr;
}

// Resolve an unqualified static const used inside one of its class methods.
// Instance fields are handled separately through `this`; static constants have
// no storage slot and are lowered directly from their initializer expression.
FieldDecl* Codegen::staticConstIdent(const std::string& name) {
    ClassInfo* ci = currentInfo_;
    int guard = 0;
    while (ci && guard++ < 64) {
        if (ci->members) {
            for (auto& d : *ci->members) {
                if (d->kind != DeclKind::Field) continue;
                auto* f = static_cast<FieldDecl*>(d.get());
                if (f->name == name && f->isStatic && f->isConst && f->initializer)
                    return f;
            }
        }
        ci = ci->base.empty() ? nullptr : findClass(ci->base);
    }
    return nullptr;
}

// ------------------------------------------------------------
// Static types
// ------------------------------------------------------------

} // namespace nz
