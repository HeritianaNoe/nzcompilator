#include "Interpolation.hpp"
#include "Diagnostics.hpp"
#include "Codegen.hpp"
#include "Lexer.hpp"
#include "Parser.hpp"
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

Type Codegen::typeOf(Expr* e) {
    if (!e) return Type();
    switch (e->kind) {
        case ExprKind::Literal: {
            switch (static_cast<LiteralExpr*>(e)->litKind) {
                case LiteralExpr::LitKind::Int:    return Type(TypeKind::Int);
                case LiteralExpr::LitKind::Double: return Type(TypeKind::Double);
                case LiteralExpr::LitKind::Bool:   return Type(TypeKind::Bool);
                case LiteralExpr::LitKind::String: return Type(TypeKind::String);
                case LiteralExpr::LitKind::Null:   return Type(TypeKind::Null);
            }
            return Type();
        }
        case ExprKind::Ident: {
            auto* id = static_cast<IdentExpr*>(e);
            auto it = localTypes_.find(id->name);
            if (it != localTypes_.end()) return it->second;
            if (FieldDecl* sc = staticConstIdent(id->name)) return sc->type;
            if (currentInfo_ && namedValues_.count("this")) {
                auto f = currentInfo_->fields.find(id->name);
                if (f != currentInfo_->fields.end()) return f->second.type;
            }
            return Type();
        }
        case ExprKind::This:
            return currentInfo_ ? Type(TypeKind::Class, currentInfo_->name) : Type();
        case ExprKind::Member: {
            auto* m = static_cast<MemberExpr*>(e);
            if (builtinBase(m)) return Type(TypeKind::Int);
            if (FieldDecl* sc = staticConst(m)) return sc->type;
            Type ot = typeOf(m->object.get());
            if (ClassInfo* ci = classOfType(ot)) {
                auto f = ci->fields.find(m->member);
                if (f != ci->fields.end()) return f->second.type;
            }
            if (m->member == "length")
                return Type(TypeKind::Int);
            if (m->member == "isEmpty") return Type(TypeKind::Bool);
            return Type();
        }
        case ExprKind::Call: {
            auto* c = static_cast<CallExpr*>(e);
            if (c->callee->kind == ExprKind::Ident) {
                const std::string& fn = static_cast<IdentExpr*>(c->callee.get())->name;
                if (fn == "nzByteLength" || fn == "nzCharCode" || fn == "nzHash") return Type(TypeKind::Int);
                if (fn == "nzByteLeft" || fn == "nzFromCharCode") return Type(TypeKind::String);
            }
            if (c->callee->kind == ExprKind::Member) {
                auto* m = static_cast<MemberExpr*>(c->callee.get());
                Type ot = typeOf(m->object.get());
                if (m->member == "isAlive" && isBuiltinClass(ot.name, "Thread")) return Type(TypeKind::Bool);
                if (isBuiltinClass(ot.name, "Future")) {
                    if (m->member == "isDone") return Type(TypeKind::Bool);
                    if (m->member == "get" && !ot.typeArgs.empty()) return ot.typeArgs[0];
                }
                if (ot.name.empty() && m->object->kind == ExprKind::Ident &&
                    findClass(static_cast<IdentExpr*>(m->object.get())->name))
                    ot.name = static_cast<IdentExpr*>(m->object.get())->name;
                if (!ot.name.empty()) {
                    if (FunctionDecl* sig = findSig(ot.name, m->member)) {
                        // Set<int>.union() returns Set<int>, not Set<T>: apply the receiver's type arguments
                        if (ClassInfo* rc = classOfType(ot); rc && !rc->typeArgs.empty())
                            return substituteType(sig->returnType, buildSubst(rc->typeParams, rc->typeArgs));
                        return sig->returnType;
                    }
                }
                if (ot.kind == TypeKind::Array && ot.element &&
                    (m->member == "max" || m->member == "min" || m->member == "sum"))
                    return *ot.element;
                if (ot.kind == TypeKind::Array && m->member == "filter") return ot;
                if (ot.kind == TypeKind::Array && m->member == "map" && c->args.size() == 1 &&
                    c->args[0]->kind == ExprKind::Lambda) {
                    Type mapped(TypeKind::Array);
                    mapped.element = std::make_shared<Type>(mappedType(static_cast<LambdaExpr*>(c->args[0].get()),
                                                                       ot.element ? *ot.element : Type()));
                    return mapped;
                }
                if (m->member == "length") return Type(TypeKind::Int);
                if (m->member == "isEmpty") return Type(TypeKind::Bool);
                if (m->member == "substring" || m->member == "trim" || m->member == "toLowerCase" || m->member == "toUpperCase" ||
                    m->member == "getMessage" || m->member == "getName" ||
                    (ot.kind == TypeKind::String && (m->member == "left" || m->member == "right" || m->member == "reverse" ||
                                                    m->member == "replace" || m->member == "replaceAll" ||
                                                    m->member == "padLeft" || m->member == "padRight" ||
                                                    m->member == "repeat")) ||
                    m->member == "toString")
                    return Type(TypeKind::String);
                if (ot.kind == TypeKind::String) {
                    if (m->member == "parseInt") return Type(TypeKind::Int);
                    if (m->member == "parseDouble") return Type(TypeKind::Double);
                    if (m->member == "parseBool") return Type(TypeKind::Bool);
                    if (m->member == "toChar" || m->member == "split") {
                        Type t(TypeKind::Array);
                        t.element = std::make_shared<Type>(TypeKind::String);
                        return t;
                    }
                }
                if (ot.kind == TypeKind::Double && m->member == "toInteger") return Type(TypeKind::Int);
                if ((ot.kind == TypeKind::Int || ot.kind == TypeKind::Double || ot.kind == TypeKind::Bool) &&
                    m->member == "toString")
                    return Type(TypeKind::String);
                return Type();
            }
            if (c->callee->kind == ExprKind::Ident) {
                const std::string& fname = static_cast<IdentExpr*>(c->callee.get())->name;
                if (currentInfo_)
                    if (FunctionDecl* sig = findSig(currentInfo_->name, fname)) return sig->returnType;
                if (fname == "readLine") return Type(TypeKind::String);
                if (!freeFns_.count(fname) && (fname == "nzFileRead" ||
                    fname == "nzPathNormalize" || fname == "nzPathJoin" || fname == "nzPathParent" ||
                    fname == "nzPathFileName" || fname == "nzPathCwd" || fname == "nzPathAbsolute" ||
                    fname == "nzPathHome" || fname == "nzPathTempDir" ||
                    fname == "nzProcLastStdout" || fname == "nzProcLastStderr" ||
                    fname == "nzProcGetEnv" || fname == "nzHttpPeerAddr" || fname == "nzHttpRecv" ||
                    fname == "nzHttpRecvAll" || fname == "nzHttpDechunk"))
                    return Type(TypeKind::String);
                if (!freeFns_.count(fname) && (fname == "nzPathIsAbsolute" || fname == "nzPathIsFile" ||
                    fname == "nzPathIsDir" || fname == "nzPathMkdir" || fname == "nzPathRemove" ||
                    fname == "nzPathCopy" || fname == "nzPathRename" ||
                    fname == "nzProcIsRunning" || fname == "nzProcKill" || fname == "nzProcSetEnv"))
                    return Type(TypeKind::Bool);
                if (!freeFns_.count(fname) && (fname == "nzProcSpawn" || fname == "nzProcWait" ||
                    fname == "nzProcExec" || fname == "nzProcCurrentPid" ||
                    fname == "nzHttpListen" || fname == "nzHttpAccept" || fname == "nzHttpConnect"))
                    return Type(TypeKind::Int);
                if (!freeFns_.count(fname) && fname == "nzPathListDir") {
                    Type arr(TypeKind::Array);
                    arr.element = std::make_shared<Type>(Type(TypeKind::String));
                    return arr;
                }
                auto it = freeFns_.find(static_cast<IdentExpr*>(c->callee.get())->name);
                if (it != freeFns_.end() && !it->second.empty()) {
                    FunctionDecl* gfn = it->second[0];
                    if (!gfn->typeParams.empty()) {
                        const bool retIsTP = gfn->returnType.kind == TypeKind::TypeParam ||
                            (gfn->returnType.typeArgs.empty() && !gfn->returnType.name.empty() &&
                             std::find(gfn->typeParams.begin(), gfn->typeParams.end(), gfn->returnType.name) != gfn->typeParams.end());
                        if (retIsTP) {
                            for (size_t i = 0; i < gfn->params.size() && i < c->args.size(); ++i) {
                                const Type& pt = gfn->params[i].type;
                                const bool paramIsTP = pt.kind == TypeKind::TypeParam ||
                                    (pt.typeArgs.empty() && !pt.name.empty() &&
                                     std::find(gfn->typeParams.begin(), gfn->typeParams.end(), pt.name) != gfn->typeParams.end());
                                if (paramIsTP && pt.name == gfn->returnType.name) {
                                    Type at = typeOf(c->args[i].get());
                                    if (at.kind != TypeKind::Unknown) return at;
                                }
                            }
                        }
                    }
                    return gfn->returnType;
                }
            }
            return Type();
        }
        case ExprKind::Construct: {
            auto* n = static_cast<ConstructExpr*>(e);
            Type t(TypeKind::Class, n->typeName);
            t.typeArgs = n->typeArgs;
            return t;
        }
        case ExprKind::Index: {
            Type ot = typeOf(static_cast<IndexExpr*>(e)->object.get());
            if (ot.kind == TypeKind::Array && ot.element) return *ot.element;
            if (ot.name == "Map" && ot.typeArgs.size() == 2) return ot.typeArgs[1];
            if (ot.kind == TypeKind::String) return Type(TypeKind::String);
            return Type();
        }
        case ExprKind::ArrayLiteral: {
            auto* al = static_cast<ArrayLiteralExpr*>(e);
            Type arr(TypeKind::Array);
            arr.element = std::make_shared<Type>(al->elements.empty() ? Type(TypeKind::Int) : typeOf(al->elements[0].get()));
            return arr;
        }
        case ExprKind::Assign:
            return typeOf(static_cast<AssignExpr*>(e)->target.get());
        case ExprKind::Ternary:
            return typeOf(static_cast<TernaryExpr*>(e)->thenExpr.get());
        case ExprKind::Binary: {
            auto* b = static_cast<BinaryExpr*>(e);
            switch (b->op) {
                case TokenType::EqEq: case TokenType::NotEq: case TokenType::Lt: case TokenType::Le:
                case TokenType::Gt: case TokenType::Ge: case TokenType::AndAnd: case TokenType::OrOr:
                    return Type(TypeKind::Bool);
                default: break;
            }
            Type l = typeOf(b->left.get()), r = typeOf(b->right.get());
            if (l.kind == TypeKind::String || r.kind == TypeKind::String) return Type(TypeKind::String);
            if (l.kind == TypeKind::Double || r.kind == TypeKind::Double) return Type(TypeKind::Double);
            return l;
        }
        default:
            return Type();
    }
}

// ------------------------------------------------------------
// Expressions
// ------------------------------------------------------------
llvm::Value* Codegen::toWide(llvm::Value* v) {
    auto* i64 = llvm::Type::getInt64Ty(*context_);
    if (v->getType()->isPointerTy()) return builder_->CreatePtrToInt(v, i64);
    return builder_->CreateBitCast(coerceValue(v, doubleTy()), i64);
}

llvm::Value* Codegen::arrayPush(llvm::Value* arr, llvm::Value* v, const Type& elem) {
    int kind = elemKindOf(elem);
    if (elem.kind == TypeKind::Unknown && v->getType()->isPointerTy()) kind = 1;
    if (kind == 1) return rt("nz_str_array_push", {arr, coerceValue(v, i8PtrTy())});
    if (kind == 2) {
        if (elem.kind != TypeKind::Double && llvm::isa<llvm::ConstantPointerNull>(v))
            return rt("nz_wide_array_push", {arr, toWide(v)});
        return rt("nz_wide_array_push", {arr, toWide(elem.kind == TypeKind::Double ? coerceValue(v, doubleTy()) : v)});
    }
    llvm::Type* want = elem.kind == TypeKind::Bool ? llvm::Type::getInt8Ty(*context_) : intTy();
    return rt("nz_int_array_push", {arr, coerceValue(coerceValue(v, want), intTy())});
}

// for (x in arr) if (lambda(x)) out.add(x);  expanded in place: no function pointer, no closure object.
llvm::Value* Codegen::genArrayFilter(llvm::Value* arr, LambdaExpr* fn, const Type& elem) {
    const int kind = elemKindOf(elem);
    llvm::Value* out = rt(kind == 1 ? "nz_str_array_new" : kind == 2 ? "nz_wide_array_new" : "nz_int_array_new", {});
    llvm::Type* ty = toLLVMType(elem);
    auto* index = createEntryBlockAlloca(currentFn_, intTy(), "filter.i");
    auto* slot = createEntryBlockAlloca(currentFn_, ty, fn->param);
    builder_->CreateStore(llvm::ConstantInt::get(intTy(), 0), index);

    // the parameter hides any variable of the same name while the lambda runs
    const bool hadValue = namedValues_.count(fn->param), hadType = localTypes_.count(fn->param);
    llvm::Value* oldValue = hadValue ? namedValues_[fn->param] : nullptr;
    const Type oldType = hadType ? localTypes_[fn->param] : Type();
    namedValues_[fn->param] = slot;
    localTypes_[fn->param] = elem;

    auto* cond = llvm::BasicBlock::Create(*context_, "filter.cond", currentFn_);
    auto* body = llvm::BasicBlock::Create(*context_, "filter.body", currentFn_);
    auto* keep = llvm::BasicBlock::Create(*context_, "filter.keep", currentFn_);
    auto* next = llvm::BasicBlock::Create(*context_, "filter.next", currentFn_);
    auto* done = llvm::BasicBlock::Create(*context_, "filter.done", currentFn_);
    builder_->CreateBr(cond);
    builder_->SetInsertPoint(cond);
    llvm::Value* i = builder_->CreateLoad(intTy(), index);
    llvm::Value* n = rt("nz_int_array_length", {arr});   // valid for every kind of array
    builder_->CreateCondBr(builder_->CreateICmpSLT(i, n), body, done);

    builder_->SetInsertPoint(body);
    LValue item;
    item.isIndex = true;
    item.arr = arr;
    item.idx = i;
    item.elem = elem;
    item.ty = ty;
    builder_->CreateStore(coerceValue(loadLValue(item), ty), slot);
    if (llvm::Value* test = genExpr(fn->body.get()))
        builder_->CreateCondBr(toConditionI1(test), keep, next);
    else
        builder_->CreateBr(next);

    builder_->SetInsertPoint(keep);
    arrayPush(out, builder_->CreateLoad(ty, slot), elem);
    builder_->CreateBr(next);

    builder_->SetInsertPoint(next);
    builder_->CreateStore(builder_->CreateAdd(builder_->CreateLoad(intTy(), index),
                                              llvm::ConstantInt::get(intTy(), 1)), index);
    builder_->CreateBr(cond);
    builder_->SetInsertPoint(done);

    if (hadValue) namedValues_[fn->param] = oldValue; else namedValues_.erase(fn->param);
    if (hadType) localTypes_[fn->param] = oldType; else localTypes_.erase(fn->param);
    return out;
}

Type Codegen::mappedType(LambdaExpr* fn, const Type& elem) {
    // bind the parameter so that T-typed bodies resolve inside generic specializations
    const bool had = localTypes_.count(fn->param);
    const Type old = had ? localTypes_[fn->param] : Type();
    localTypes_[fn->param] = elem;
    Type result = typeOf(fn->body.get());
    if (had) localTypes_[fn->param] = old; else localTypes_.erase(fn->param);
    if (result.kind == TypeKind::Unknown || result.kind == TypeKind::TypeParam) result = fn->resultType;
    return result;
}

llvm::Value* Codegen::genArrayMap(llvm::Value* arr, LambdaExpr* fn, const Type& elem) {
    const Type mapped = mappedType(fn, elem);
    const int kind = elemKindOf(mapped);
    llvm::Value* out = rt(kind == 1 ? "nz_str_array_new" : kind == 2 ? "nz_wide_array_new" : "nz_int_array_new", {});
    llvm::Type* ty = toLLVMType(elem);
    auto* index = createEntryBlockAlloca(currentFn_, intTy(), "map.i");
    auto* slot = createEntryBlockAlloca(currentFn_, ty, fn->param);
    builder_->CreateStore(llvm::ConstantInt::get(intTy(), 0), index);

    // the parameter hides any variable of the same name while the lambda runs
    const bool hadValue = namedValues_.count(fn->param), hadType = localTypes_.count(fn->param);
    llvm::Value* oldValue = hadValue ? namedValues_[fn->param] : nullptr;
    const Type oldType = hadType ? localTypes_[fn->param] : Type();
    namedValues_[fn->param] = slot;
    localTypes_[fn->param] = elem;

    auto* cond = llvm::BasicBlock::Create(*context_, "map.cond", currentFn_);
    auto* body = llvm::BasicBlock::Create(*context_, "map.body", currentFn_);
    auto* done = llvm::BasicBlock::Create(*context_, "map.done", currentFn_);
    builder_->CreateBr(cond);
    builder_->SetInsertPoint(cond);
    llvm::Value* i = builder_->CreateLoad(intTy(), index);
    llvm::Value* n = rt("nz_int_array_length", {arr});   // valid for every kind of array
    builder_->CreateCondBr(builder_->CreateICmpSLT(i, n), body, done);

    builder_->SetInsertPoint(body);
    LValue item;
    item.isIndex = true;
    item.arr = arr;
    item.idx = i;
    item.elem = elem;
    item.ty = ty;
    builder_->CreateStore(coerceValue(loadLValue(item), ty), slot);
    llvm::Value* value = fn->body->kind == ExprKind::ArrayLiteral && mapped.element
        ? genArrayLiteral(static_cast<ArrayLiteralExpr*>(fn->body.get()), elemKindOf(*mapped.element), mapped.element.get())
        : genExpr(fn->body.get());
    if (value) arrayPush(out, value, mapped);
    builder_->CreateStore(builder_->CreateAdd(builder_->CreateLoad(intTy(), index),
                                              llvm::ConstantInt::get(intTy(), 1)), index);
    builder_->CreateBr(cond);
    builder_->SetInsertPoint(done);

    if (hadValue) namedValues_[fn->param] = oldValue; else namedValues_.erase(fn->param);
    if (hadType) localTypes_[fn->param] = oldType; else localTypes_.erase(fn->param);
    return out;
}

llvm::Value* Codegen::genArrayLiteral(ArrayLiteralExpr* lit, int kind, const Type* declElem) {
    std::vector<llvm::Value*> elems;
    Type elem;
    if (declElem) elem = *declElem;
    else if (!lit->elements.empty()) elem = typeOf(lit->elements[0].get());
    for (auto& el : lit->elements) {
        llvm::Value* v = nullptr;
        if (el->kind == ExprKind::ArrayLiteral) {
            const Type* inner = (declElem && declElem->kind == TypeKind::Array) ? declElem->element.get() : nullptr;
            v = genArrayLiteral(static_cast<ArrayLiteralExpr*>(el.get()), inner ? elemKindOf(*inner) : -1, inner);
        } else {
            v = genExpr(el.get());
        }
        if (v) elems.push_back(v);
    }
    if (kind < 0) {
        kind = elemKindOf(elem);
        if (elem.kind == TypeKind::Unknown && !elems.empty() && elems[0]->getType()->isPointerTy()) kind = 1;
    }
    const char* ctor = kind == 1 ? "nz_str_array_new" : kind == 2 ? "nz_wide_array_new" : "nz_int_array_new";
    llvm::Value* arr = rt(ctor, {});
    for (auto* v : elems) {
        if (kind == 1) rt("nz_str_array_push", {arr, coerceValue(v, i8PtrTy())});
        else if (kind == 2) rt("nz_wide_array_push", {arr, toWide(v)});
        else rt("nz_int_array_push", {arr, coerceValue(v, intTy())});
    }
    return arr;
}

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
        case ExprKind::Construct:      return genConstruct(static_cast<ConstructExpr*>(e));
        case ExprKind::Ternary:  return genTernary(static_cast<TernaryExpr*>(e));
        case ExprKind::This: {
            auto it = namedValues_.find("this");
            if (it != namedValues_.end()) return it->second;
            return llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(ptrTy()));
        }
        case ExprKind::Index: {
            auto* ix = static_cast<IndexExpr*>(e);
            if (isMapExpr(ix->object.get())) return genMapCall(ix, "get", nullptr);
            if (typeOf(ix->object.get()).kind == TypeKind::String) {   // s[i] : one-character string, read-only
                llvm::Value* str = genExpr(ix->object.get());
                llvm::Value* idx = genExpr(ix->index.get());
                if (!str || !idx) return nullptr;
                return callRuntime(module_->getFunction("nz_str_char_at"), {str, coerceValue(idx, intTy())}, "chat");
            }
            LValue lv;
            if (!genLValue(e, lv)) return nullptr;
            return loadLValue(lv);
        }
        case ExprKind::ArrayLiteral:
            return genArrayLiteral(static_cast<ArrayLiteralExpr*>(e), -1);
        default:
            return nullptr;
    }
}

// Element description read by nz_array_to_string (runtime/nz_runtime.c).
std::string Codegen::arrayDescriptor(const Type& elem) {
    switch (elem.kind) {
        case TypeKind::Int:    return "i";
        case TypeKind::Bool:   return "b";
        case TypeKind::String: return "s";
        case TypeKind::Double: return "d";
        case TypeKind::Enum:   return "e";
        case TypeKind::Array:
            return elem.element ? "[" + arrayDescriptor(*elem.element) : "x";
        default: break;
    }
    if (enumVariants_.count(elem.name)) return "e";
    ClassInfo* ci = classOfType(elem);
    if (ci && !ci->isStruct) {
        FunctionDecl* sig = findSig(ci->name, "toString");
        if (sig && !sig->isStatic && sig->params.empty() && sig->returnType.kind == TypeKind::String)
            return "o" + std::to_string(slotIndex_["toString"]) + ";";
    }
    return elem.kind == TypeKind::Unknown ? "i" : "x";
}

llvm::Value* Codegen::stringify(Expr* e, llvm::Value* v) {
    if (!v) return nullptr;
    if (e && v->getType()->isPointerTy()) {
        Type at = typeOf(e);
        if (at.kind == TypeKind::Array && at.element)
            return rt("nz_array_to_string", {v, getOrCreateString(arrayDescriptor(*at.element))});
    }
    if (e && v->getType()->isPointerTy()) {
        Type t = typeOf(e);
        ClassInfo* ci = classOfType(t);
        if (t.kind != TypeKind::Array && ci && !ci->isStruct) {
            FunctionDecl* sig = findSig(ci->name, "toString");
            if (sig && !sig->isStatic && sig->params.empty() && sig->returnType.kind == TypeKind::String)
                return rt("nz_obj_to_string", {v, llvm::ConstantInt::get(intTy(), slotIndex_["toString"])});
        }
    }
    return toStringValue(v);
}

llvm::Value* Codegen::toStringValue(llvm::Value* v) {
    if (!v) return nullptr;
    llvm::Type* t = v->getType();
    if (t->isIntegerTy(1)) return callRuntime(module_->getFunction("nz_str_from_bool"), {v});
    if (t->isIntegerTy(8)) return rt("nz_str_from_bool8", {v});
    if (t->isIntegerTy())  return callRuntime(module_->getFunction("nz_str_from_int"), {coerceValue(v, intTy())});
    if (t->isFloatingPointTy()) return callRuntime(module_->getFunction("nz_str_from_double"), {coerceValue(v, doubleTy())});
    if (t->isPointerTy()) return v;
    return nullptr;
}

static long long parseNzIntLiteral(const std::string& s) {
    unsigned long long v = 0;
    int base = 10;
    if (!nz::parseIntLiteral(s, v, base)) return 0;
    return static_cast<long long>(v);
}

llvm::Value* Codegen::genLiteral(LiteralExpr* lit) {
    switch (lit->litKind) {
        case LiteralExpr::LitKind::Int:
            return llvm::ConstantInt::get(intTy(), parseNzIntLiteral(lit->value));
        case LiteralExpr::LitKind::Double:
            return llvm::ConstantFP::get(doubleTy(), std::stod(lit->value));
        case LiteralExpr::LitKind::Bool:
            return llvm::ConstantInt::get(llvm::Type::getInt8Ty(*context_), lit->value == "true" ? 1 : 0);
        case LiteralExpr::LitKind::String: {
            auto concatFn = module_->getFunction("nz_str_concat");
            llvm::Value* result = nullptr;
            size_t exprIndex = 0;
            for (auto& [isExpr, text] : splitInterpolation(lit->value)) {
                llvm::Value* piece = nullptr;
                if (!isExpr) {
                    piece = getOrCreateString(text);
                } else {
                    // parsed and type-checked once, by the semantic analyzer
                    Expr* ex = exprIndex < lit->interpolated.size() ? lit->interpolated[exprIndex].get() : nullptr;
                    ++exprIndex;
                    llvm::Value* v = ex ? genExpr(ex) : nullptr;
                    piece = v ? stringify(ex, v) : nullptr;
                    if (piece) piece = rt("nz_str_or_null", {piece});
                    if (!piece) piece = getOrCreateString("{" + text + "}");
                }
                result = result ? builder_->CreateCall(concatFn, {result, piece}, "istr") : piece;
            }
            return result ? result : getOrCreateString("");
        }
        case LiteralExpr::LitKind::Null:
            return llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(ptrTy()));
    }
    return nullptr;
}

llvm::Value* Codegen::genIdent(IdentExpr* id) {
    auto it = namedValues_.find(id->name);
    if (it != namedValues_.end()) {
        if (auto* ai = llvm::dyn_cast<llvm::AllocaInst>(it->second))
            return builder_->CreateLoad(ai->getAllocatedType(), ai, id->name);
        if (auto* gv = llvm::dyn_cast<llvm::GlobalVariable>(it->second))
            return builder_->CreateLoad(gv->getValueType(), gv, id->name);
        return it->second;
    }
    if (FieldDecl* sc = staticConstIdent(id->name))
        return genExpr(sc->initializer.get());
    if (currentInfo_ && namedValues_.count("this")) {
        llvm::Type* fty = nullptr;
        if (llvm::Value* addr = fieldAddr(namedValues_["this"], currentInfo_, id->name, nullptr, &fty))
            return builder_->CreateLoad(fty, addr, id->name);
    }
    auto fit = functions_.find(id->name);
    if (fit != functions_.end()) return fit->second;
    if (auto* f = module_->getFunction(id->name)) return f;
    return nullptr;
}

// ---- l-values -------------------------------------------------------------
bool Codegen::genLValue(Expr* target, LValue& lv) {
    switch (target->kind) {
        case ExprKind::Ident: {
            auto* id = static_cast<IdentExpr*>(target);
            auto it = namedValues_.find(id->name);
            if (it != namedValues_.end()) {
                if (auto* ai = llvm::dyn_cast<llvm::AllocaInst>(it->second)) {
                    lv.addr = ai; lv.ty = ai->getAllocatedType();
                    return true;
                }
                if (auto* gv = llvm::dyn_cast<llvm::GlobalVariable>(it->second)) {
                    lv.addr = gv; lv.ty = gv->getValueType();
                    return true;
                }
                return false;
            }
            if (currentInfo_ && namedValues_.count("this")) {
                llvm::Type* fty = nullptr;
                if (llvm::Value* addr = fieldAddr(namedValues_["this"], currentInfo_, id->name, nullptr, &fty)) {
                    lv.addr = addr; lv.ty = fty;
                    return true;
                }
            }
            return false;
        }
        case ExprKind::Member: {
            auto* m = static_cast<MemberExpr*>(target);
            llvm::Value* obj = genExpr(m->object.get());
            if (!obj) return false;
            ClassInfo* ci = classOfType(typeOf(m->object.get()));
            if (!ci || !ci->fields.count(m->member)) ci = classWithField(m->member);
            llvm::Type* fty = nullptr;
            if (ci && ci->fields.count(m->member)) requireObject(obj);
            llvm::Value* addr = fieldAddr(obj, ci, m->member, nullptr, &fty);
            if (!addr) return false;
            lv.addr = addr; lv.ty = fty;
            return true;
        }
        case ExprKind::Index: {
            auto* ix = static_cast<IndexExpr*>(target);
            llvm::Value* arr = genExpr(ix->object.get());
            llvm::Value* idx = genExpr(ix->index.get());
            if (!arr || !idx) return false;
            lv.isIndex = true;
            lv.arr = arr;
            lv.idx = coerceValue(idx, intTy());
            Type at = typeOf(ix->object.get());
            if (at.element) lv.elem = *at.element;
            lv.ty = lv.elem.kind == TypeKind::Unknown ? intTy() : toLLVMType(lv.elem);
            return true;
        }
        default:
            return false;
    }
}

llvm::Value* Codegen::loadLValue(const LValue& lv) {
    if (!lv.isIndex) return builder_->CreateLoad(lv.ty, lv.addr);
    switch (elemKindOf(lv.elem)) {
        case 1: return rt("nz_str_array_get", {lv.arr, lv.idx});
        case 2: {
            llvm::Value* w = rt("nz_wide_array_get", {lv.arr, lv.idx});
            return lv.ty->isPointerTy() ? builder_->CreateIntToPtr(w, lv.ty) : builder_->CreateBitCast(w, lv.ty);
        }
        default: {
            llvm::Value* v = rt("nz_int_array_get", {lv.arr, lv.idx});
            return lv.ty->isIntegerTy(8) ? builder_->CreateTrunc(v, lv.ty) : v;
        }
    }
}

void Codegen::storeLValue(const LValue& lv, llvm::Value* v) {
    if (!v) return;
    if (!lv.isIndex) {
        builder_->CreateStore(coerceValue(v, lv.ty), lv.addr);
        return;
    }
    switch (elemKindOf(lv.elem)) {
        case 1: rt("nz_str_array_set", {lv.arr, lv.idx, coerceValue(v, i8PtrTy())}); break;
        case 2: rt("nz_wide_array_set", {lv.arr, lv.idx, toWide(coerceValue(v, lv.ty))}); break;
        default: rt("nz_int_array_set", {lv.arr, lv.idx, coerceValue(coerceValue(v, lv.ty), intTy())}); break;
    }
}

// ---- operators ------------------------------------------------------------
llvm::Value* Codegen::emitBinaryOp(TokenType op, llvm::Value* L, llvm::Value* R) {
    if (!L || !R) return nullptr;

    if (op == TokenType::Plus && (L->getType()->isPointerTy() || R->getType()->isPointerTy())) {
        llvm::Value* a = toStringValue(L);
        llvm::Value* b = toStringValue(R);
        if (a && b) return callRuntime(module_->getFunction("nz_str_concat"), {a, b}, "cat");
    }

    const bool equality = op == TokenType::EqEq || op == TokenType::NotEq;
    if (llvm::isa<llvm::ConstantPointerNull>(L) && !R->getType()->isPointerTy())
        L = zeroOf(R->getType()->isIntegerTy(1) ? llvm::Type::getInt8Ty(*context_) : R->getType());
    if (llvm::isa<llvm::ConstantPointerNull>(R) && !L->getType()->isPointerTy())
        R = zeroOf(L->getType()->isIntegerTy(1) ? llvm::Type::getInt8Ty(*context_) : L->getType());

    if (L->getType() != R->getType()) {
        if (L->getType()->isFloatingPointTy() || R->getType()->isFloatingPointTy()) {
            L = coerceValue(L, doubleTy());
            R = coerceValue(R, doubleTy());
        } else if (L->getType()->isIntegerTy() && R->getType()->isIntegerTy()) {
            if (L->getType()->getIntegerBitWidth() > R->getType()->getIntegerBitWidth()) R = coerceValue(R, L->getType());
            else L = coerceValue(L, R->getType());
        }
    }

    if (equality && L->getType()->isDoubleTy()) {
        llvm::Value* eq = builder_->CreateFCmpOEQ(L, R);
        return op == TokenType::EqEq ? eq : builder_->CreateNot(eq);
    }

    const bool isFP = L->getType()->isFloatingPointTy();
    if (!isFP && (op == TokenType::Slash || op == TokenType::Percent) && L->getType()->isIntegerTy(64)) {
        // Divide by the value the check returns: the data dependency keeps the backend from
        // scheduling the division (which traps on x86) before the check.
        R = rt("nz_check_divisor", {R});
        // INT64_MIN / -1 overflows (UB in LLVM, SIGFPE on x86): divide by 1 and negate instead
        auto* minusOne = llvm::ConstantInt::getSigned(intTy(), -1);
        llvm::Value* isNeg1 = builder_->CreateICmpEQ(R, minusOne);
        llvm::Value* safe = builder_->CreateSelect(isNeg1, llvm::ConstantInt::get(intTy(), 1), R);
        if (op == TokenType::Percent) return builder_->CreateSRem(L, safe, "rem");  // x % -1 == x % 1 == 0
        llvm::Value* q = builder_->CreateSDiv(L, safe, "div");
        return builder_->CreateSelect(isNeg1, builder_->CreateNeg(L), q);
    }
    switch (op) {
        case TokenType::Plus:    return isFP ? builder_->CreateFAdd(L, R, "fadd") : builder_->CreateAdd(L, R, "add");
        case TokenType::Minus:   return isFP ? builder_->CreateFSub(L, R, "fsub") : builder_->CreateSub(L, R, "sub");
        case TokenType::Star:    return isFP ? builder_->CreateFMul(L, R, "fmul") : builder_->CreateMul(L, R, "mul");
        case TokenType::Slash:   return isFP ? builder_->CreateFDiv(L, R, "fdiv") : builder_->CreateSDiv(L, R, "div");
        case TokenType::Percent: return isFP ? builder_->CreateFRem(L, R, "frem") : builder_->CreateSRem(L, R, "rem");
        case TokenType::BitOr: case TokenType::BitAnd: case TokenType::BitXor:
        case TokenType::Shl:   case TokenType::Shr: {
            if (isFP || !L->getType()->isIntegerTy() || !R->getType()->isIntegerTy()) {
                std::cerr << Diagnostics::plain("", "Operator needs an int: bitwise/shift operators require integer operands") << "\n";
                failed_ = true;
                Diagnostics::errorReported();
                return nullptr;
            }
            switch (op) {
                case TokenType::BitOr:  return builder_->CreateOr(L, R, "bor");
                case TokenType::BitAnd: return builder_->CreateAnd(L, R, "band");
                case TokenType::BitXor: return builder_->CreateXor(L, R, "bxor");
                default: {
                    llvm::Value* cnt = builder_->CreateAnd(R, llvm::ConstantInt::get(R->getType(), L->getType()->getIntegerBitWidth() - 1), "shcnt");
                    return op == TokenType::Shl ? builder_->CreateShl(L, cnt, "shl") : builder_->CreateAShr(L, cnt, "shr");
                }
            }
        }
        case TokenType::EqEq:    return isFP ? builder_->CreateFCmpOEQ(L, R, "feq") : builder_->CreateICmpEQ(L, R, "eq");
        case TokenType::NotEq: return isFP ? builder_->CreateFCmpONE(L, R, "fne") : builder_->CreateICmpNE(L, R, "ne");
        case TokenType::Lt:    return isFP ? builder_->CreateFCmpOLT(L, R, "flt") : builder_->CreateICmpSLT(L, R, "lt");
        case TokenType::Le:    return isFP ? builder_->CreateFCmpOLE(L, R, "fle") : builder_->CreateICmpSLE(L, R, "le");
        case TokenType::Gt:    return isFP ? builder_->CreateFCmpOGT(L, R, "fgt") : builder_->CreateICmpSGT(L, R, "gt");
        case TokenType::Ge:    return isFP ? builder_->CreateFCmpOGE(L, R, "fge") : builder_->CreateICmpSGE(L, R, "ge");
        default:               return nullptr;
    }
}

llvm::Value* Codegen::genBinary(BinaryExpr* b) {
    if (b->op == TokenType::AndAnd) {
        llvm::Value* lhsBool = toConditionI1(genExpr(b->left.get()));
        if (!lhsBool) {
            codegenError(b->location, "cannot generate code for the left operand of '&&'/'||'");
            lhsBool = llvm::ConstantInt::getFalse(*context_);
        }

        llvm::BasicBlock* lhsBB   = builder_->GetInsertBlock();
        auto* rhsBB   = llvm::BasicBlock::Create(*context_, "and.rhs", currentFn_);
        auto* mergeBB = llvm::BasicBlock::Create(*context_, "and.merge", currentFn_);

        builder_->CreateCondBr(lhsBool, rhsBB, mergeBB);

        builder_->SetInsertPoint(rhsBB);
        llvm::Value* rhsBool = toConditionI1(genExpr(b->right.get()));
        if (!rhsBool) {
            codegenError(b->location, "cannot generate code for the right operand of '&&'/'||'");
            rhsBool = llvm::ConstantInt::getFalse(*context_);
        }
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
        if (!lhsBool) {
            codegenError(b->location, "cannot generate code for the left operand of '&&'/'||'");
            lhsBool = llvm::ConstantInt::getFalse(*context_);
        }

        llvm::BasicBlock* lhsBB   = builder_->GetInsertBlock();
        auto* rhsBB   = llvm::BasicBlock::Create(*context_, "or.rhs", currentFn_);
        auto* mergeBB = llvm::BasicBlock::Create(*context_, "or.merge", currentFn_);

        builder_->CreateCondBr(lhsBool, mergeBB, rhsBB);

        builder_->SetInsertPoint(rhsBB);
        llvm::Value* rhsBool = toConditionI1(genExpr(b->right.get()));
        if (!rhsBool) {
            codegenError(b->location, "cannot generate code for the right operand of '&&'/'||'");
            rhsBool = llvm::ConstantInt::getFalse(*context_);
        }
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
    if (b->op == TokenType::Plus && L && R && (typeOf(b->left.get()).kind == TypeKind::String ||
                                               typeOf(b->right.get()).kind == TypeKind::String)) {
        L = stringify(b->left.get(), L);
        R = stringify(b->right.get(), R);
    }
    if ((b->op == TokenType::EqEq || b->op == TokenType::NotEq) && L && R &&
        L->getType()->isPointerTy() && R->getType()->isPointerTy() &&
        (typeOf(b->left.get()).kind == TypeKind::String || typeOf(b->right.get()).kind == TypeKind::String) &&
        typeOf(b->left.get()).kind != TypeKind::Null && typeOf(b->right.get()).kind != TypeKind::Null) {
        llvm::Value* eq = callRuntime(module_->getFunction("nz_str_equals"), {L, R}, "streq");
        return b->op == TokenType::EqEq ? eq : builder_->CreateNot(eq, "strne");
    }
    const bool ordering = b->op == TokenType::Lt || b->op == TokenType::Le ||
                          b->op == TokenType::Gt || b->op == TokenType::Ge;
    if (ordering && L && R && (L->getType()->isPointerTy() || R->getType()->isPointerTy())) {
        // Never compare addresses: only strings have an order.
        if (!L->getType()->isPointerTy() || !R->getType()->isPointerTy() ||
            (typeOf(b->left.get()).kind != TypeKind::String && typeOf(b->right.get()).kind != TypeKind::String)) {
            codegenError(b->location, "'<', '<=', '>' and '>=' compare two numbers or two strings");
            return nullptr;
        }
        llvm::Value* cmp = callRuntime(module_->getFunction("nz_str_compare"), {L, R}, "strcmp");
        return emitBinaryOp(b->op, cmp, llvm::ConstantInt::get(cmp->getType(), 0));
    }
    // Element-wise array ±*/ scalar (or scalar ±*/ array): [1,2,3]*2 → [2,4,6]
    Type lt = typeOf(b->left.get());
    Type rt = typeOf(b->right.get());
    auto isNum = [](const Type& t) { return t.kind == TypeKind::Int || t.kind == TypeKind::Double; };
    if (L && R && (b->op == TokenType::Plus || b->op == TokenType::Minus || b->op == TokenType::Star ||
                   b->op == TokenType::Slash || b->op == TokenType::Percent) &&
        ((lt.kind == TypeKind::Array && isNum(rt)) || (rt.kind == TypeKind::Array && isNum(lt)))) {
        bool leftIsArr = lt.kind == TypeKind::Array;
        Type arrTy = leftIsArr ? lt : rt;
        Type elemTy = arrTy.element ? *arrTy.element : Type(TypeKind::Int);
        if (elemTy.kind != TypeKind::Int && elemTy.kind != TypeKind::Double) {
            codegenError(b->location, "element-wise array arithmetic requires int[] or double[]");
            return nullptr;
        }
        llvm::Value* arr = leftIsArr ? L : R;
        llvm::Value* scalar = leftIsArr ? R : L;
        // only support array on left for simplicity of index order; swap if needed by adjusting later
        if (!leftIsArr) {
            // scalar op array: still produce new array of same shape
            // for - / % order matters: we keep left scalar? No, example is array op scalar.
            // Support both by applying scalar to each element in the natural left-op-right sense.
        }
        llvm::Function* lenFn = module_->getFunction("nz_int_array_length");
        llvm::Function* newFn = module_->getFunction(elemTy.kind == TypeKind::Double ? "nz_wide_array_new" : "nz_int_array_new");
        llvm::Function* getFn = module_->getFunction(elemTy.kind == TypeKind::Double ? "nz_wide_array_get" : "nz_int_array_get");
        llvm::Function* pushFn = module_->getFunction(elemTy.kind == TypeKind::Double ? "nz_wide_array_push" : "nz_int_array_push");
        if (!lenFn || !newFn || !getFn || !pushFn) {
            codegenError(b->location, "missing runtime helpers for array arithmetic");
            return nullptr;
        }
        llvm::Value* n = builder_->CreateCall(lenFn, {arr}, "arr.len");
        llvm::Value* out = builder_->CreateCall(newFn, {}, "arr.out");
        // Coerce scalar once, outside the loop
        if (elemTy.kind == TypeKind::Double) {
            if (!scalar->getType()->isFloatingPointTy())
                scalar = builder_->CreateSIToFP(scalar, doubleTy());
        } else {
            if (scalar->getType()->isFloatingPointTy())
                scalar = builder_->CreateFPToSI(scalar, intTy());
            else if (scalar->getType() != intTy())
                scalar = builder_->CreateSExtOrTrunc(scalar, intTy());
        }
        // for (i = 0; i < n; i++) out.push( arr[i] op scalar )
        llvm::Function* fn = builder_->GetInsertBlock()->getParent();
        auto* pre = builder_->GetInsertBlock();
        auto* loop = llvm::BasicBlock::Create(*context_, "arr.op.loop", fn);
        auto* body = llvm::BasicBlock::Create(*context_, "arr.op.body", fn);
        auto* after = llvm::BasicBlock::Create(*context_, "arr.op.after", fn);
        llvm::Value* zero = llvm::ConstantInt::get(intTy(), 0);
        builder_->CreateBr(loop);
        builder_->SetInsertPoint(loop);
        auto* i = builder_->CreatePHI(intTy(), 2, "i");
        i->addIncoming(zero, pre);
        builder_->CreateCondBr(builder_->CreateICmpSLT(i, n), body, after);
        builder_->SetInsertPoint(body);
        llvm::Value* elem = builder_->CreateCall(getFn, {arr, i}, "elem");
        if (elemTy.kind == TypeKind::Double) {
            // wide stores double as i64 bits
            elem = builder_->CreateBitCast(elem, doubleTy());
        }
        llvm::Value* res = leftIsArr ? emitBinaryOp(b->op, elem, scalar)
                                     : emitBinaryOp(b->op, scalar, elem);
        if (elemTy.kind == TypeKind::Double) {
            res = builder_->CreateBitCast(res, intTy());
        }
        builder_->CreateCall(pushFn, {out, res});
        llvm::Value* next = builder_->CreateAdd(i, llvm::ConstantInt::get(intTy(), 1));
        i->addIncoming(next, builder_->GetInsertBlock());
        builder_->CreateBr(loop);
        builder_->SetInsertPoint(after);
        return out;
    }
    return emitBinaryOp(b->op, L, R);
}

llvm::Value* Codegen::genUnary(UnaryExpr* u) {
    if (u->op == TokenType::PlusPlus || u->op == TokenType::MinusMinus) {
        LValue lv;
        if (!genLValue(u->operand.get(), lv)) return nullptr;
        llvm::Value* cur = loadLValue(lv);
        llvm::Value* one = cur->getType()->isFloatingPointTy()
            ? static_cast<llvm::Value*>(llvm::ConstantFP::get(cur->getType(), 1.0))
            : static_cast<llvm::Value*>(llvm::ConstantInt::get(cur->getType(), 1));
        bool inc = u->op == TokenType::PlusPlus;
        llvm::Value* next = cur->getType()->isFloatingPointTy()
            ? (inc ? builder_->CreateFAdd(cur, one, "inc") : builder_->CreateFSub(cur, one, "dec"))
            : (inc ? builder_->CreateAdd(cur, one, "inc")  : builder_->CreateSub(cur, one, "dec"));
        storeLValue(lv, next);
        return u->postfix ? cur : next;
    }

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
        case TokenType::BitNot:
            if (!v->getType()->isIntegerTy()) {
                std::cerr << Diagnostics::format(u->location, "error", "Operator '~' needs an int") << "\n";
                failed_ = true;
                Diagnostics::errorReported();
                return nullptr;
            }
            return builder_->CreateNot(v, "bnot");
        default:
            return v;
    }
}

bool Codegen::isMapExpr(Expr* e) {
    Type t = typeOf(e);
    return t.name == "Map" && t.typeArgs.size() == 2;
}

// m[k] -> m.get(k)   and   m[k] = v -> m.put(k, v). The operands are borrowed, then given back.
llvm::Value* Codegen::genMapCall(IndexExpr* ix, const char* method, ExprPtr* value) {
    auto member = std::make_unique<MemberExpr>(ix->location, std::move(ix->object), method);
    MemberExpr* mp = member.get();
    std::vector<ExprPtr> args;
    args.push_back(std::move(ix->index));
    if (value) args.push_back(std::move(*value));
    CallExpr call(ix->location, std::move(member), std::move(args));
    llvm::Value* result = genCall(&call);
    ix->object = std::move(mp->object);
    ix->index = std::move(call.args[0]);
    if (value) *value = std::move(call.args[1]);
    return result;
}

llvm::Value* Codegen::genAssign(AssignExpr* a) {
    if (a->target->kind == ExprKind::Index) {
        auto* ix = static_cast<IndexExpr*>(a->target.get());
        if (isMapExpr(ix->object.get())) return genMapCall(ix, "put", &a->value);
    }
    LValue lv;
    if (!genLValue(a->target.get(), lv)) {
        return genExpr(a->value.get());
    }

    llvm::Value* rhs;
    if (a->value->kind == ExprKind::ArrayLiteral)
    {
        Type tt = typeOf(a->target.get());
        rhs = genArrayLiteral(static_cast<ArrayLiteralExpr*>(a->value.get()),
                              tt.element ? elemKindOf(*tt.element) : -1, tt.element.get());
    }
    else
        rhs = genExpr(a->value.get());
    if (!rhs) return nullptr;

    TokenType bop = TokenType::Assign;
    switch (a->location.type) {
        case TokenType::PlusEq:    bop = TokenType::Plus;    break;
        case TokenType::MinusEq:   bop = TokenType::Minus;   break;
        case TokenType::StarEq:    bop = TokenType::Star;    break;
        case TokenType::SlashEq:   bop = TokenType::Slash;   break;
        case TokenType::PercentEq: bop = TokenType::Percent; break;
        case TokenType::BitOrEq:   bop = TokenType::BitOr;   break;
        case TokenType::BitAndEq:  bop = TokenType::BitAnd;  break;
        case TokenType::BitXorEq:  bop = TokenType::BitXor;  break;
        case TokenType::ShlEq:     bop = TokenType::Shl;     break;
        case TokenType::ShrEq:     bop = TokenType::Shr;     break;
        default: break;
    }
    if (bop != TokenType::Assign) {
        llvm::Value* combined = emitBinaryOp(bop, loadLValue(lv), rhs);
        if (!combined) return nullptr;
        rhs = combined;
    }
    rhs = coerceValue(rhs, lv.ty);
    storeLValue(lv, rhs);
    return rhs;
}

llvm::Value* Codegen::emitVirtualCall(llvm::Value* obj, FunctionDecl* sig, const std::string& method,
                                      std::vector<Expr*> argExprs) {
    std::unordered_map<std::string, Type> subst;
    std::vector<llvm::Value*> args{obj};
    for (size_t i = 0; i < sig->params.size(); ++i) {
        llvm::Value* v = nullptr;
        if (i < argExprs.size()) v = genExpr(argExprs[i]);
        else if (sig->params[i].defaultValue) v = genExpr(sig->params[i].defaultValue.get());
        Type ptType = sig->params[i].type;
        if (!subst.empty()) ptType = substituteType(ptType, subst);
        llvm::Type* pt = toLLVMType(ptType);
        args.push_back(v ? coerceValue(v, pt) : zeroOf(pt));
    }
    for (size_t i = sig->params.size(); i < argExprs.size(); ++i) genExpr(argExprs[i]);

    llvm::FunctionType* fty = methodType(sig);
    unsigned slot = slotIndex_[method];
    requireObject(obj);
    llvm::Value* vt = builder_->CreateLoad(ptrTy(), obj, "vtable");
    llvm::Value* gep = builder_->CreateConstInBoundsGEP1_64(ptrTy(), vt, slot, "slot");
    llvm::Value* fp = builder_->CreateLoad(ptrTy(), gep, "fn");
    return builder_->CreateCall(fty, fp, args);
}

Codegen::MethodInfo* Codegen::findStaticMethod(ClassInfo* start, const std::string& name) {
    for (ClassInfo* k = start; k; k = k->base.empty() ? nullptr : findClass(k->base)) {
        auto m = k->methods.find(name);
        if (m != k->methods.end() && m->second.fn && m->second.decl && m->second.decl->isStatic)
            return &m->second;
    }
    return nullptr;
}

llvm::Value* Codegen::emitStaticCall(MethodInfo* mi, CallExpr* c) {
    auto scoreMatch = [&](const std::vector<Param>& params) -> int {
        size_t minA = 0;
        for (const auto& p : params) if (!p.defaultValue) ++minA;
        if (c->args.size() < minA || c->args.size() > params.size()) return -1;
        int score = 0;
        for (size_t i = 0; i < c->args.size(); ++i) {
            Type at = typeOf(c->args[i].get());
            const Type& pt = params[i].type;
            if (at.kind == TypeKind::Unknown || pt.kind == TypeKind::Unknown || pt.kind == TypeKind::TypeParam) {
                score += 1; continue;
            }
            if (mangleType(at) == mangleType(pt)) score += 10;
            else if ((at.kind == TypeKind::Int || at.kind == TypeKind::Double) &&
                     (pt.kind == TypeKind::Int || pt.kind == TypeKind::Double))
                score += (at.kind == pt.kind) ? 8 : 4;
            else return -1;
        }
        score += 2 * (int)(params.size() == c->args.size());
        return score;
    };

    FunctionDecl* decl = nullptr;
    llvm::Function* fn = nullptr;
    int best = -1;
    auto consider = [&](FunctionDecl* d, llvm::Function* f) {
        if (!d || !f) return;
        int s = scoreMatch(d->params);
        if (s > best) { best = s; decl = d; fn = f; }
    };
    consider(mi->decl, mi->fn);
    for (size_t i = 0; i < mi->overloads.size(); ++i) {
        llvm::Function* ofn = (i < mi->overloadFns.size()) ? mi->overloadFns[i] : nullptr;
        consider(mi->overloads[i], ofn);
    }
    if (!fn && mi->fn && mi->decl) { decl = mi->decl; fn = mi->fn; }
    if (!fn || !decl) return nullptr;
    std::vector<llvm::Value*> args;
    auto& ps = decl->params;
    for (size_t i = 0; i < ps.size(); ++i) {
        // a missing trailing argument takes the declared default value
        Expr* source = i < c->args.size() ? c->args[i].get() : ps[i].defaultValue.get();
        if (!source) return nullptr;
        llvm::Value* v = genExpr(source);
        if (!v) return nullptr;
        args.push_back(coerceValue(v, toLLVMType(ps[i].type)));
    }
    return builder_->CreateCall(fn, args);
}

llvm::Value* Codegen::genCall(CallExpr* c) {
    if (c->callee->kind == ExprKind::Ident) {
        auto* id = static_cast<IdentExpr*>(c->callee.get());
        if (id->name == "write") {
            if (c->args.empty()) return nullptr;
            llvm::Value* first = genExpr(c->args[0].get());
            if (!first) return nullptr;
            if (first->getType()->isIntegerTy(64)) return rt("nz_write_int", {first});
            llvm::Value* text = stringify(c->args[0].get(), first);
            return text ? rt("nz_write", {text}) : nullptr;
        }
        if (id->name == "nzNow" && c->args.empty()) return rt("nz_now", {});
        // Natives used by lib/io.nz & lib/nz/io.nz
        if (id->name == "nzFileWrite" && c->args.size() == 3) {
            llvm::Value* p = genExpr(c->args[0].get());
            llvm::Value* t = genExpr(c->args[1].get());
            llvm::Value* m = coerceValue(genExpr(c->args[2].get()), intTy());
            return callRuntime(module_->getFunction("nz_file_write"), {p, t, m});
        }
        if ((id->name == "nzFileRead" || id->name == "nzFileExists") && c->args.size() == 1) {
            const char* rtName = id->name == "nzFileRead" ? "nz_file_read" : "nz_file_exists";
            return callRuntime(module_->getFunction(rtName), {genExpr(c->args[0].get())});
        }
        if (id->name == "nzFileWriteBytes" && c->args.size() == 3) {
            llvm::Value* p = genExpr(c->args[0].get());
            llvm::Value* a = genExpr(c->args[1].get());
            llvm::Value* m = coerceValue(genExpr(c->args[2].get()), intTy());
            return callRuntime(module_->getFunction("nz_file_write_bytes"), {p, a, m});
        }
        if (id->name == "nzFileReadBytes" && c->args.size() == 1) {
            return callRuntime(module_->getFunction("nz_file_read_bytes"),
                                        {genExpr(c->args[0].get())}, "bytes");
        }
        if (id->name == "nzFileSize" && c->args.size() == 1) {
            return callRuntime(module_->getFunction("nz_file_size"),
                                        {genExpr(c->args[0].get())}, "fsize");
        }
        if (id->name == "nzRandomHex" && c->args.size() == 1)
            return rt("nz_random_hex", {genExpr(c->args[0].get())});
        if (id->name == "nzHmacSha256Hex" && c->args.size() == 2)
            return rt("nz_hmac_sha256_hex", {genExpr(c->args[0].get()), genExpr(c->args[1].get())});
        if (id->name == "nzPbkdf2Hex" && c->args.size() == 3)
            return rt("nz_pbkdf2_hex", {genExpr(c->args[0].get()), genExpr(c->args[1].get()), genExpr(c->args[2].get())});
        if (id->name == "nzByteLength" && c->args.size() == 1)
            return callRuntime(module_->getFunction("nz_byte_length"), {genExpr(c->args[0].get())}, "blen");
        if (id->name == "nzByteLeft" && c->args.size() == 2)
            return callRuntime(module_->getFunction("nz_byte_left"),
                {genExpr(c->args[0].get()), coerceValue(genExpr(c->args[1].get()), intTy())}, "bleft");
        if (id->name == "nzCharCode" && c->args.size() == 2) {
            return callRuntime(module_->getFunction("nz_char_code"),
                {genExpr(c->args[0].get()), coerceValue(genExpr(c->args[1].get()), intTy())}, "ccode");
        }
        if (id->name == "nzFromCharCode" && c->args.size() == 1) {
            return callRuntime(module_->getFunction("nz_from_char_code"),
                {coerceValue(genExpr(c->args[0].get()), intTy())}, "fcode");
        }

        // Path natives
        if (id->name == "nzPathNormalize" && c->args.size() == 1)
            return rt("nz_path_normalize", {coerceValue(genExpr(c->args[0].get()), i8PtrTy())});
        if (id->name == "nzPathJoin" && c->args.size() == 2)
            return rt("nz_path_join", {coerceValue(genExpr(c->args[0].get()), i8PtrTy()),
                                        coerceValue(genExpr(c->args[1].get()), i8PtrTy())});
        if (id->name == "nzPathParent" && c->args.size() == 1)
            return rt("nz_path_parent", {coerceValue(genExpr(c->args[0].get()), i8PtrTy())});
        if (id->name == "nzPathFileName" && c->args.size() == 1)
            return rt("nz_path_filename", {coerceValue(genExpr(c->args[0].get()), i8PtrTy())});
        if (id->name == "nzPathIsAbsolute" && c->args.size() == 1)
            return rt("nz_path_is_absolute", {coerceValue(genExpr(c->args[0].get()), i8PtrTy())});
        if (id->name == "nzPathIsFile" && c->args.size() == 1)
            return rt("nz_path_is_file", {coerceValue(genExpr(c->args[0].get()), i8PtrTy())});
        if (id->name == "nzPathIsDir" && c->args.size() == 1)
            return rt("nz_path_is_dir", {coerceValue(genExpr(c->args[0].get()), i8PtrTy())});
        if (id->name == "nzPathMkdir" && c->args.size() == 2)
            return rt("nz_path_mkdir", {coerceValue(genExpr(c->args[0].get()), i8PtrTy()),
                                         coerceValue(genExpr(c->args[1].get()), intTy())});
        if (id->name == "nzPathRemove" && c->args.size() == 2)
            return rt("nz_path_remove", {coerceValue(genExpr(c->args[0].get()), i8PtrTy()),
                                         coerceValue(genExpr(c->args[1].get()), intTy())});
        if (id->name == "nzPathListDir" && c->args.size() == 1)
            return rt("nz_path_list_dir", {coerceValue(genExpr(c->args[0].get()), i8PtrTy())});
        if (id->name == "nzPathCwd" && c->args.empty())
            return rt("nz_path_cwd", {});
        if (id->name == "nzPathAbsolute" && c->args.size() == 1)
            return rt("nz_path_absolute", {coerceValue(genExpr(c->args[0].get()), i8PtrTy())});
        if (id->name == "nzPathCopy" && c->args.size() == 2)
            return rt("nz_path_copy", {coerceValue(genExpr(c->args[0].get()), i8PtrTy()),
                                       coerceValue(genExpr(c->args[1].get()), i8PtrTy())});
        if (id->name == "nzPathRename" && c->args.size() == 2)
            return rt("nz_path_rename", {coerceValue(genExpr(c->args[0].get()), i8PtrTy()),
                                         coerceValue(genExpr(c->args[1].get()), i8PtrTy())});
        if (id->name == "nzPathHome" && c->args.empty())
            return rt("nz_path_home", {});
        if (id->name == "nzPathTempDir" && c->args.empty())
            return rt("nz_path_temp_dir", {});

        // Process natives
        if (id->name == "nzProcSpawn" && c->args.size() == 3)
            return rt("nz_proc_spawn", {coerceValue(genExpr(c->args[0].get()), i8PtrTy()),
                                        coerceValue(genExpr(c->args[1].get()), ptrTy()),
                                        coerceValue(genExpr(c->args[2].get()), i8PtrTy())});
        if (id->name == "nzProcIsRunning" && c->args.size() == 1)
            return rt("nz_proc_is_running", {coerceValue(genExpr(c->args[0].get()), intTy())});
        if (id->name == "nzProcWait" && c->args.size() == 1)
            return rt("nz_proc_wait", {coerceValue(genExpr(c->args[0].get()), intTy())});
        if (id->name == "nzProcKill" && c->args.size() == 1)
            return rt("nz_proc_kill", {coerceValue(genExpr(c->args[0].get()), intTy())});
        if (id->name == "nzProcExec" && c->args.size() == 3)
            return rt("nz_proc_exec", {coerceValue(genExpr(c->args[0].get()), i8PtrTy()),
                                       coerceValue(genExpr(c->args[1].get()), ptrTy()),
                                       coerceValue(genExpr(c->args[2].get()), i8PtrTy())});
        if (id->name == "nzProcLastStdout" && c->args.empty())
            return rt("nz_proc_last_stdout", {});
        if (id->name == "nzProcLastStderr" && c->args.empty())
            return rt("nz_proc_last_stderr", {});
        if (id->name == "nzProcGetEnv" && c->args.size() == 1)
            return rt("nz_proc_get_env", {coerceValue(genExpr(c->args[0].get()), i8PtrTy())});
        if (id->name == "nzProcSetEnv" && c->args.size() == 2)
            return rt("nz_proc_set_env", {coerceValue(genExpr(c->args[0].get()), i8PtrTy()),
                                          coerceValue(genExpr(c->args[1].get()), i8PtrTy())});
        if (id->name == "nzProcCurrentPid" && c->args.empty())
            return rt("nz_proc_current_pid", {});

        // Command line (nz.system: System.args())
        if (id->name == "nzArgs" && c->args.empty())
            return rt("nz_args", {});

        // Hash of a Map key, consistent with `==`: text for strings, value for numbers, identity otherwise.
        if (id->name == "nzHash" && c->args.size() == 1) {
            llvm::Value* v = genExpr(c->args[0].get());
            if (v->getType()->isFloatingPointTy())
                return rt("nz_hash_double", {coerceValue(v, doubleTy())});
            if (v->getType()->isIntegerTy())
                return rt("nz_hash_int", {builder_->CreateSExtOrTrunc(v, intTy())});
            const bool text = typeOf(c->args[0].get()).kind == TypeKind::String;
            return rt(text ? "nz_hash_str" : "nz_hash_ptr", {v});
        }

        // Throw an exception of a given kind (nz.exception: Err.failKind)
        if (id->name == "nzThrow" && c->args.size() == 2)
            return rt("nz_throw_kind", {coerceValue(genExpr(c->args[0].get()), i8PtrTy()),
                                        coerceValue(genExpr(c->args[1].get()), i8PtrTy())});

        // Exit (nz.system)
        if (id->name == "nzExit" && c->args.size() == 1)
            return rt("nz_exit", {coerceValue(genExpr(c->args[0].get()), intTy())});

        // HTTP socket natives
        if (id->name == "nzHttpListen" && c->args.size() == 2)
            return rt("nz_http_listen", {coerceValue(genExpr(c->args[0].get()), i8PtrTy()),
                                         coerceValue(genExpr(c->args[1].get()), intTy())});
        if (id->name == "nzHttpAccept" && c->args.size() == 1)
            return rt("nz_http_accept", {coerceValue(genExpr(c->args[0].get()), intTy())});
        if (id->name == "nzHttpPeerAddr" && c->args.size() == 1)
            return rt("nz_http_peer_addr", {coerceValue(genExpr(c->args[0].get()), intTy())});
        if (id->name == "nzHttpRecv" && c->args.size() == 2)
            return rt("nz_http_recv", {coerceValue(genExpr(c->args[0].get()), intTy()),
                                       coerceValue(genExpr(c->args[1].get()), intTy())});
        if (id->name == "nzHttpSend" && c->args.size() == 2)
            return rt("nz_http_send", {coerceValue(genExpr(c->args[0].get()), intTy()),
                                       coerceValue(genExpr(c->args[1].get()), i8PtrTy())});
        if (id->name == "nzHttpClose" && c->args.size() == 1)
            return rt("nz_http_close", {coerceValue(genExpr(c->args[0].get()), intTy())});
        if (id->name == "nzHttpConnect" && c->args.size() == 3)
            return rt("nz_http_connect", {coerceValue(genExpr(c->args[0].get()), i8PtrTy()),
                                          coerceValue(genExpr(c->args[1].get()), intTy()),
                                          coerceValue(genExpr(c->args[2].get()), intTy())});
        if (id->name == "nzHttpRecvAll" && c->args.size() == 2)
            return rt("nz_http_recv_all", {coerceValue(genExpr(c->args[0].get()), intTy()),
                                           coerceValue(genExpr(c->args[1].get()), intTy())});
        if (id->name == "nzHttpDechunk" && c->args.size() == 1)
            return rt("nz_http_dechunk", {coerceValue(genExpr(c->args[0].get()), i8PtrTy())});

        // Console input.
        if (id->name == "readLine" && c->args.empty())
            return callRuntime(module_->getFunction("nz_read_line"), {}, "line");
        if (currentInfo_ && !functions_.count(id->name) && !namedValues_.count(id->name)) {
            if (MethodInfo* sm = findStaticMethod(currentInfo_, id->name))
                return emitStaticCall(sm, c);
        }
        if (currentInfo_ && namedValues_.count("this") && !functions_.count(id->name)) {
            if (FunctionDecl* sig = findSig(currentInfo_->name, id->name); sig && !sig->isStatic) {
                std::vector<Expr*> as;
                for (auto& a : c->args) as.push_back(a.get());
                std::string slot = id->name;
                if (!currentInfo_->isTemplate) {
                    if (FunctionDecl* best = pickOverload(currentInfo_->name, id->name, c)) {
                        const std::string key = id->name + "#" + mangleFunction(id->name, best->params);
                        if (slotIndex_.count(key)) { sig = best; slot = key; }
                    }
                }
                return emitVirtualCall(namedValues_["this"], sig, slot, as);
            }
        }
    }

    if (c->callee->kind == ExprKind::Member) {
        auto* mem = static_cast<MemberExpr*>(c->callee.get());
        const std::string& method = mem->member;

        if (mem->object->kind == ExprKind::Ident && static_cast<IdentExpr*>(mem->object.get())->name == "Thread" &&
            !namedValues_.count("Thread") && !findClass("Thread")) {
            if (method == "sleep" && c->args.size() == 1)
                return rt("nz_thread_sleep", {coerceValue(genExpr(c->args[0].get()), intTy())});
            return codegenError(mem->location, "unknown static method Thread." + method + " (use Thread.sleep(ms))");
        }
        {
            Type bt = typeOf(mem->object.get());
            if (bt.kind != TypeKind::Array && isBuiltinClass(bt.name, "Future")) {      // nz.system Future<T>
                if (!c->args.empty()) return codegenError(mem->location, "Future." + method + "() takes no argument");
                if (method == "isDone") return rt("nz_future_is_done", {genExpr(mem->object.get())});
                if (method == "get") {
                    if (bt.typeArgs.empty()) return codegenError(mem->location, "Future.get(): the type argument is unknown (write Future<int> name = ...)");
                    llvm::Value* slot = rt("nz_future_get", {genExpr(mem->object.get())});
                    return fromFutureSlot(slot, toLLVMType(bt.typeArgs[0]));
                }
                return codegenError(mem->location, "unknown method Future." + method + "() (available: get, isDone)");
            }
            const bool isThread = isBuiltinClass(bt.name, "Thread"), isLock = isBuiltinClass(bt.name, "Lock");
            if (bt.kind != TypeKind::Array && (isThread || isLock)) {
                const char* fn = nullptr;
                if (isThread && method == "start") fn = "nz_thread_start";
                if (isThread && method == "wait") fn = "nz_thread_wait";
                if (isThread && method == "isAlive") fn = "nz_thread_is_alive";
                if (isLock && method == "lock") fn = "nz_lock_lock";
                if (isLock && method == "unlock") fn = "nz_lock_unlock";
                if (!fn || !c->args.empty())
                    return codegenError(mem->location, "unknown method " + bt.name + "." + method + "()");
                return rt(fn, {genExpr(mem->object.get())});
            }
            if (bt.kind == TypeKind::Class && isBuiltinClass(bt.name, "ThreadPool")) {
                if (method == "submit") return genThreadPoolSubmit(mem, c);
                if (!c->args.empty())
                    return codegenError(mem->location, "ThreadPool." + method + "() takes no arguments");
                if (method == "wait") return rt("nz_thread_pool_wait", {genExpr(mem->object.get())});
                if (method == "shutdown") return rt("nz_thread_pool_shutdown", {genExpr(mem->object.get())});
                if (method == "size") return rt("nz_thread_pool_size", {genExpr(mem->object.get())});
                return codegenError(mem->location, "unknown ThreadPool method '" + method +
                                    "' (available: submit, wait, shutdown, size)");
            }
        }

        if (mem->object->kind == ExprKind::Ident) {
            auto* oid = static_cast<IdentExpr*>(mem->object.get());
            if (oid->name == "Math") {
                if (method == "seed" && c->args.size() >= 1) {
                    llvm::Value* s = coerceValue(genExpr(c->args[0].get()), intTy());
                    return callRuntime(module_->getFunction("nz_rand_seed"), {s});
                }
                if (method == "random" && c->args.empty()) {
                    return callRuntime(module_->getFunction("nz_rand_double"), {}, "rnd");
                }
                if (method == "randomInt" && c->args.empty()) {
                    return callRuntime(module_->getFunction("nz_rand"), {}, "rndi");
                }
                if (method == "randomRange" && c->args.size() >= 2) {
                    llvm::Value* lo = coerceValue(genExpr(c->args[0].get()), intTy());
                    llvm::Value* hi = coerceValue(genExpr(c->args[1].get()), intTy());
                    return callRuntime(module_->getFunction("nz_rand_range"), {lo, hi}, "rndr");
                }
            }
            if (!namedValues_.count(oid->name) && !(currentInfo_ && currentInfo_->fields.count(oid->name))) {
                if (ClassInfo* sc = findClass(oid->name)) {
                    if (MethodInfo* sm = findStaticMethod(sc, method))
                        return emitStaticCall(sm, c);
                }
            }
        }

        Type ot = typeOf(mem->object.get());
        ClassInfo* otCi = classOfType(ot);
        const bool userType = otCi || (!ot.name.empty() && ifaces_.count(ot.name));

        if (ot.kind != TypeKind::Array) {
            FunctionDecl* sig = nullptr;
            if (otCi) sig = findSig(otCi->name, method);
            if (!sig && userType) sig = findSig(ot.name, method);
            // Fallback by method name only when the receiver's static type is unknown. A value
            // of a built-in type (string, int, double, bool) must never be dispatched to a
            // same-named user-class method (List.contains, Regex.replace, ...): it is not an
            // object and the virtual call would read a vtable from a C string / integer.
            const bool builtinValue = ot.kind == TypeKind::String || ot.kind == TypeKind::Int ||
                                      ot.kind == TypeKind::Double || ot.kind == TypeKind::Bool;
            if (!sig && !builtinValue) sig = findSigAnywhere(method);
            if (sig && !sig->isStatic) {
                llvm::Value* obj = genExpr(mem->object.get());
                if (obj) {
                    if (otCi && !otCi->isTemplate) {
                        // Overload by argument types. The receiver's class need not declare the
                        // name itself: all the overloads may be inherited.
                        FunctionDecl* bestDecl = pickOverload(otCi->name, method, c);
                        llvm::Function* bestFn = bestDecl
                            ? findImpl(otCi->name, method + "#" + mangleFunction(method, bestDecl->params))
                            : nullptr;
                        // no typed match (lambda, empty array...): the class's own declaration
                        auto mit = otCi->methods.find(method);
                        if (!bestFn && mit != otCi->methods.end() && mit->second.fn) {
                            if (!bestDecl) bestDecl = mit->second.decl;
                            bestFn = mit->second.fn;
                        }
                        if (bestFn) {
                            std::vector<llvm::Value*> args{obj};
                            auto& ps = bestDecl->params;
                            for (size_t i = 0; i < ps.size(); ++i) {
                                llvm::Value* v = nullptr;
                                if (i < c->args.size()) v = genExpr(c->args[i].get());
                                else if (ps[i].defaultValue) v = genExpr(ps[i].defaultValue.get());
                                Type pt = ps[i].type;
                                if (!otCi->typeArgs.empty() && !otCi->typeParams.empty()) {
                                    auto subst = buildSubst(otCi->typeParams, otCi->typeArgs);
                                    pt = substituteType(pt, subst);
                                }
                                args.push_back(v ? coerceValue(v, toLLVMType(pt)) : zeroOf(toLLVMType(pt)));
                            }
                            requireObject(obj);   // same NullPointerException as the virtual path
                            // A subclass may override this signature: the object, not the
                            // variable's declared type, decides which body runs.
                            const std::string signature = mangleFunction(method, bestDecl->params);
                            if (isOverridden(otCi->name, method, signature)) {
                                llvm::Value* vt = builder_->CreateLoad(ptrTy(), obj, "vtable");
                                llvm::Value* gep = builder_->CreateConstInBoundsGEP1_64(
                                    ptrTy(), vt, slotIndex_[method + "#" + signature], "slot");
                                llvm::Value* fp = builder_->CreateLoad(ptrTy(), gep, "fn");
                                return builder_->CreateCall(bestFn->getFunctionType(), fp, args);
                            }
                            return builder_->CreateCall(bestFn, args);
                        }
                    }
                    std::vector<Expr*> as;
                    for (auto& a : c->args) as.push_back(a.get());
                    return emitVirtualCall(obj, sig, method, as);
                }
            }
        }

        /* Static Int.parseInt / toBinaryString / toHexString / toOctalString and
           Double.parseDouble were removed. Use string.parseInt() / int.toString(Base)
           / s.parseDouble() / value.toString() instead. */

        llvm::Value* obj = genExpr(mem->object.get());
        const int strArr = arrayElemIsString(ot);

        const bool isStr = (ot.kind == TypeKind::String) ||
                           (obj && obj->getType()->isPointerTy() && ot.kind != TypeKind::Array &&
                            ot.kind != TypeKind::Class && ot.kind != TypeKind::Struct);
        if (isStr && obj) {
            auto sarg = [&](size_t i) {
                return coerceValue(genExpr(c->args[i].get()), i8PtrTy());
            };
            auto iarg = [&](size_t i) {
                return coerceValue(genExpr(c->args[i].get()), intTy());
            };
            // catch variable of an exception: e.getMessage() / e.getName() (the exception kind)
            if (method == "getMessage" && c->args.empty())
                return obj;
            if (method == "getName" && c->args.empty()) {
                if (mem->object->kind == ExprKind::Ident) {
                    auto kit = namedValues_.find(static_cast<IdentExpr*>(mem->object.get())->name + "$kind");
                    if (kit != namedValues_.end())
                        return builder_->CreateLoad(i8PtrTy(), kit->second, "exname");
                }
                return getOrCreateString("Exception");
            }
            if (method == "startsWith" && c->args.size() >= 1)
                return callRuntime(module_->getFunction("nz_str_starts_with"), {obj, sarg(0)}, "sw");
            if (method == "endsWith" && c->args.size() >= 1)
                return callRuntime(module_->getFunction("nz_str_ends_with"), {obj, sarg(0)}, "ew");
            if (method == "substring") {
                if (c->args.size() >= 2)
                    return callRuntime(module_->getFunction("nz_str_substring2"),
                                                {obj, iarg(0), iarg(1)}, "sub");
                if (c->args.size() >= 1)
                    return callRuntime(module_->getFunction("nz_str_substring"),
                                                {obj, iarg(0)}, "sub");
            }
            if (method == "indexOf" && c->args.size() >= 2)
                return callRuntime(module_->getFunction("nz_str_index_of_from"), {obj, sarg(0), iarg(1)}, "idxf");
            if (method == "indexOf" && c->args.size() >= 1)
                return callRuntime(module_->getFunction("nz_str_index_of"), {obj, sarg(0)}, "idx");
            if (method == "lastIndexOf" && c->args.size() >= 1)
                return callRuntime(module_->getFunction("nz_str_last_index_of"), {obj, sarg(0)}, "lidx");
            if (method == "toLowerCase" && c->args.empty())
                return callRuntime(module_->getFunction("nz_str_to_lower"), {obj}, "low");
            if (method == "toUpperCase" && c->args.empty())
                return callRuntime(module_->getFunction("nz_str_to_upper"), {obj}, "up");
            if (method == "trim" && c->args.empty())
                return callRuntime(module_->getFunction("nz_str_trim"), {obj}, "trim");
            if (method == "isEmpty" && c->args.empty())
                return callRuntime(module_->getFunction("nz_str_is_empty"), {obj}, "str.empty");
            if (method == "length" && c->args.empty())
                return callRuntime(module_->getFunction("nz_str_length"), {obj}, "slen");
            if (method == "contains" && c->args.size() >= 1)
                return callRuntime(module_->getFunction("nz_str_contains"), {obj, sarg(0)}, "cont");
            if (method == "replace" && c->args.size() >= 2)
                return callRuntime(module_->getFunction("nz_str_replace"), {obj, sarg(0), sarg(1)}, "repl");
            if (method == "replaceAll" && c->args.size() >= 2)
                return callRuntime(module_->getFunction("nz_str_replace_all"), {obj, sarg(0), sarg(1)}, "repla");
            if (method == "split" && c->args.size() >= 1)
                return callRuntime(module_->getFunction("nz_str_split"), {obj, sarg(0)}, "split");
            if (method == "padLeft" && c->args.size() >= 1) {
                llvm::Value* pad = c->args.size() >= 2 ? sarg(1) : builder_->CreateGlobalStringPtr(" ");
                return callRuntime(module_->getFunction("nz_str_pad_left"), {obj, iarg(0), pad}, "padl");
            }
            if (method == "padRight" && c->args.size() >= 1) {
                llvm::Value* pad = c->args.size() >= 2 ? sarg(1) : builder_->CreateGlobalStringPtr(" ");
                return callRuntime(module_->getFunction("nz_str_pad_right"), {obj, iarg(0), pad}, "padr");
            }
            if (method == "left" && c->args.size() == 1)
                return callRuntime(module_->getFunction("nz_str_left"), {obj, iarg(0)}, "left");
            if (method == "right" && c->args.size() == 1)
                return callRuntime(module_->getFunction("nz_str_right"), {obj, iarg(0)}, "right");
            if (method == "reverse" && c->args.empty())
                return callRuntime(module_->getFunction("nz_str_reverse"), {obj}, "rev");
            if (method == "toChar" && c->args.empty())
                return callRuntime(module_->getFunction("nz_str_to_char"), {obj}, "tochar");
            if (method == "repeat" && c->args.size() >= 1)
                return callRuntime(module_->getFunction("nz_str_repeat"), {obj, iarg(0)}, "rep");
            if (method == "parseInt") {
                if (c->args.empty())
                    return callRuntime(module_->getFunction("nz_parse_int"), {obj}, "pint");
                if (c->args.size() == 1) {
                    llvm::Value* base = coerceValue(genExpr(c->args[0].get()), intTy());
                    return callRuntime(module_->getFunction("nz_parse_int_base"), {obj, base}, "pint.base");
                }
            }
            if (method == "parseDouble" && c->args.empty())
                return callRuntime(module_->getFunction("nz_parse_double"), {obj}, "pdbl");
            if (method == "parseBool" && c->args.empty())
                return callRuntime(module_->getFunction("nz_parse_bool"), {obj}, "pbool");
        }

        /* Instance methods on int / double / bool values */
        if (ot.kind == TypeKind::Int && obj) {
            if (method == "toString") {
                if (c->args.empty())
                    return callRuntime(module_->getFunction("nz_str_from_int"),
                                       {coerceValue(obj, intTy())}, "itoa");
                if (c->args.size() == 1) {
                    llvm::Value* base = coerceValue(genExpr(c->args[0].get()), intTy());
                    return callRuntime(module_->getFunction("nz_int_to_base"),
                                       {coerceValue(obj, intTy()), base}, "radix");
                }
            }
        }
        if (ot.kind == TypeKind::Double && obj) {
            if (method == "toString" && c->args.empty())
                return callRuntime(module_->getFunction("nz_str_from_double"),
                                   {coerceValue(obj, doubleTy())}, "dtoa");
            if (method == "toInteger" && c->args.empty())
                return callRuntime(module_->getFunction("nz_double_to_int"),
                                   {coerceValue(obj, doubleTy())}, "dtoi");
        }
        if (ot.kind == TypeKind::Bool && obj) {
            if (method == "toString" && c->args.empty())
                return callRuntime(module_->getFunction("nz_str_from_bool8"),
                                   {coerceValue(obj, llvm::Type::getInt8Ty(*context_))}, "btoa");
        }

        const Type elem = (ot.kind == TypeKind::Array && ot.element) ? *ot.element : Type();
        if (method == "filter" && ot.kind == TypeKind::Array && obj && c->args.size() == 1 &&
            c->args[0]->kind == ExprKind::Lambda)
            return genArrayFilter(obj, static_cast<LambdaExpr*>(c->args[0].get()), elem);
        if (method == "map" && ot.kind == TypeKind::Array && obj && c->args.size() == 1 &&
            c->args[0]->kind == ExprKind::Lambda)
            return genArrayMap(obj, static_cast<LambdaExpr*>(c->args[0].get()), elem);
        (void)strArr;
        if ((method == "add" || method == "append") && c->args.size() == 1 && obj) {
            llvm::Value* val;
            if (c->args[0]->kind == ExprKind::ArrayLiteral && elem.kind == TypeKind::Array && elem.element)
                val = genArrayLiteral(static_cast<ArrayLiteralExpr*>(c->args[0].get()),
                                      elemKindOf(*elem.element), elem.element.get());
            else
                val = genExpr(c->args[0].get());
            if (val) return arrayPush(obj, val, elem);
        }
        if (ot.kind == TypeKind::Array && obj) {
            const int k = elemKindOf(elem);
            const bool isDouble = elem.kind == TypeKind::Double;
            if (method == "insert" && c->args.size() == 2) {
                llvm::Value* idx = coerceValue(genExpr(c->args[0].get()), intTy());
                llvm::Value* val;
                if (c->args[1]->kind == ExprKind::ArrayLiteral && elem.kind == TypeKind::Array && elem.element)
                    val = genArrayLiteral(static_cast<ArrayLiteralExpr*>(c->args[1].get()),
                                          elemKindOf(*elem.element), elem.element.get());
                else
                    val = genExpr(c->args[1].get());
                if (!val) return nullptr;
                if (k == 1) return rt("nz_str_array_insert", {obj, idx, coerceValue(val, i8PtrTy())});
                if (k == 2)
                    return rt("nz_wide_array_insert", {obj, idx, toWide(isDouble ? coerceValue(val, doubleTy()) : val)});
                llvm::Type* want = elem.kind == TypeKind::Bool ? llvm::Type::getInt8Ty(*context_) : intTy();
                return rt("nz_int_array_insert", {obj, idx, coerceValue(coerceValue(val, want), intTy())});
            }
            if (method == "reverse") return rt(k == 1 ? "nz_str_array_reverse" : "nz_int_array_reverse", {obj});
            if (method == "sort")
                return rt(k == 1 ? "nz_str_array_sort" : isDouble ? "nz_double_array_sort" : "nz_int_array_sort", {obj});
            if (method == "max" || method == "min" || method == "sum") {
                const std::string fn = std::string(isDouble ? "nz_double_array_" : "nz_int_array_") + method;
                return callRuntime(module_->getFunction(fn), {obj}, method.c_str());
            }
        }
        if ((method == "removeAt" || method == "remove") && c->args.size() == 1 && obj) {
            llvm::Value* arg = genExpr(c->args[0].get());
            const int k = elemKindOf(elem);
            if (method == "removeAt") {
                llvm::Value* idx = coerceValue(arg, intTy());
                return rt(k == 1 ? "nz_str_array_remove" : k == 2 ? "nz_wide_array_remove" : "nz_int_array_remove", {obj, idx});
            }
            if (k == 1) return rt("nz_str_array_remove_value", {obj, coerceValue(arg, i8PtrTy())});
            if (k == 2) return rt("nz_wide_array_remove_value", {obj, toWide(arg)});
            return rt("nz_int_array_remove_value", {obj, coerceValue(arg, intTy())});
        }
        if (method == "length" && obj)
            return callRuntime(module_->getFunction("nz_int_array_length"), {obj});
        if (method == "isEmpty" && obj)
            return callRuntime(module_->getFunction("nz_int_array_is_empty"), {obj});

        return obj ? obj : llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(ptrTy()));
    }

    if (c->callee->kind == ExprKind::Ident) {
        auto* id = static_cast<IdentExpr*>(c->callee.get());
        auto fit = freeFns_.find(id->name);
        // Non-generic overloads: pick best match by argument types then call mangled LLVM function
        if (fit != freeFns_.end() && !fit->second.empty() && fit->second[0]->typeParams.empty()) {
            FunctionDecl* best = nullptr;
            int bestScore = -1;
            for (auto* cand : fit->second) {
                size_t minA = 0;
                for (auto& p : cand->params) if (!p.defaultValue) ++minA;
                if (c->args.size() < minA || c->args.size() > cand->params.size()) continue;
                int score = 0;
                bool ok = true;
                for (size_t i = 0; i < c->args.size(); ++i) {
                    Type at = typeOf(c->args[i].get());
                    const Type& pt = cand->params[i].type;
                    if (at.kind == TypeKind::Unknown || pt.kind == TypeKind::Unknown ||
                        pt.kind == TypeKind::TypeParam) { score += 1; continue; }
                    if (mangleType(at) == mangleType(pt)) score += 10;
                    else if ((at.kind == TypeKind::Int || at.kind == TypeKind::Double) &&
                             (pt.kind == TypeKind::Int || pt.kind == TypeKind::Double))
                        score += (at.kind == pt.kind) ? 8 : 4;
                    else { ok = false; break; }
                }
                if (!ok) continue;
                score += 2 * (int)(cand->params.size() == c->args.size());
                if (score > bestScore) { bestScore = score; best = cand; }
            }
            if (!best) best = fit->second[0];
            if (best) {
                std::string key = (fit->second.size() == 1) ? best->name
                                                           : mangleFunction(best->name, best->params);
                auto lit = functions_.find(key);
                if (lit != functions_.end()) {
                    llvm::Function* f = lit->second;
                    std::vector<llvm::Value*> args;
                    size_t i = 0;
                    for (auto argIt = f->arg_begin(); argIt != f->arg_end(); ++argIt, ++i) {
                        llvm::Value* v = nullptr;
                        if (i < c->args.size()) v = genExpr(c->args[i].get());
                        else if (i < best->params.size() && best->params[i].defaultValue)
                            v = genExpr(best->params[i].defaultValue.get());
                        args.push_back(v ? coerceValue(v, argIt->getType()) : zeroOf(argIt->getType()));
                    }
                    return builder_->CreateCall(f, args);
                }
            }
        }
        if (fit != freeFns_.end() && !fit->second.empty() && !fit->second[0]->typeParams.empty()) {
            FunctionDecl* gfn = fit->second[0];
            std::unordered_map<std::string, Type> inferred;
            const auto& tps = gfn->typeParams;
            auto isTypeParamRef = [&](const Type& t) -> bool {
                if (t.typeArgs.empty() && !t.name.empty() &&
                    (t.kind == TypeKind::TypeParam || t.kind == TypeKind::Class || t.kind == TypeKind::Generic))
                    return std::find(tps.begin(), tps.end(), t.name) != tps.end();
                return false;
            };
            std::function<bool(const Type&, const Type&)> infer =
                [&](const Type& formal, const Type& actual) -> bool {
                    if (isTypeParamRef(formal)) {
                        auto it = inferred.find(formal.name);
                        if (it == inferred.end()) {
                            inferred.emplace(formal.name, actual);
                            return actual.kind != TypeKind::Unknown;
                        }
                        return mangleType(it->second) == mangleType(actual);
                    }
                    if (formal.kind == TypeKind::Array) {
                        if (actual.kind != TypeKind::Array || !formal.element || !actual.element) return false;
                        return infer(*formal.element, *actual.element);
                    }
                    if ((formal.kind == TypeKind::Generic || formal.kind == TypeKind::Class ||
                         formal.isGenericInst()) &&
                        !formal.typeArgs.empty()) {
                        if (formal.name != actual.name || formal.typeArgs.size() != actual.typeArgs.size()) return false;
                        for (size_t j = 0; j < formal.typeArgs.size(); ++j)
                            if (!infer(formal.typeArgs[j], actual.typeArgs[j])) return false;
                        return true;
                    }
                    return true;
                };
            for (size_t i = 0; i < gfn->params.size() && i < c->args.size(); ++i) {
                Type actual = typeOf(c->args[i].get());
                if (!infer(gfn->params[i].type, actual))
                    return codegenError(c->args[i]->location,
                        "cannot infer consistent generic type arguments for function '" + gfn->name + "'");
            }

            std::vector<Type> typeArgsForParams;
            typeArgsForParams.reserve(gfn->typeParams.size());
            for (const auto& tpName : gfn->typeParams) {
                auto it = inferred.find(tpName);
                if (it == inferred.end())
                    return codegenError(c->location,
                        "cannot infer generic type parameter '" + tpName + "' for function '" + gfn->name + "'");
                typeArgsForParams.push_back(it->second);
            }
            llvm::Function* spec = getOrSpecializeFreeFn(gfn, typeArgsForParams);
            if (!spec) return nullptr;
            std::vector<llvm::Value*> args;
            size_t i = 0;
            for (auto argIt = spec->arg_begin(); argIt != spec->arg_end(); ++argIt, ++i) {
                llvm::Value* v = nullptr;
                if (i < c->args.size()) v = genExpr(c->args[i].get());
                else if (i < gfn->params.size() && gfn->params[i].defaultValue)
                    v = genExpr(gfn->params[i].defaultValue.get());
                args.push_back(v ? coerceValue(v, argIt->getType()) : zeroOf(argIt->getType()));
            }
            return builder_->CreateCall(spec, args);
        }
    }

    llvm::Value* callee = genExpr(c->callee.get());
    if (!callee) return nullptr;
    if (auto* f = llvm::dyn_cast<llvm::Function>(callee)) {
        std::vector<llvm::Value*> args;
        FunctionDecl* decl = nullptr;
        if (c->callee->kind == ExprKind::Ident) {
            auto it = freeFns_.find(static_cast<IdentExpr*>(c->callee.get())->name);
            if (it != freeFns_.end() && !it->second.empty()) {
                decl = it->second[0];
                for (auto* cand : it->second) {
                    size_t minA = 0;
                    for (auto& p : cand->params) if (!p.defaultValue) ++minA;
                    if (c->args.size() >= minA && c->args.size() <= cand->params.size()) {
                        decl = cand;
                        if (cand->params.size() == c->args.size()) break;
                    }
                }
            }
        }
        size_t i = 0;
        for (auto argIt = f->arg_begin(); argIt != f->arg_end(); ++argIt, ++i) {
            llvm::Value* v = nullptr;
            if (i < c->args.size()) v = genExpr(c->args[i].get());
            else if (decl && i < decl->params.size() && decl->params[i].defaultValue)
                v = genExpr(decl->params[i].defaultValue.get());
            args.push_back(v ? coerceValue(v, argIt->getType()) : zeroOf(argIt->getType()));
        }
        return builder_->CreateCall(f, args);
    }
    return nullptr;
}

llvm::Value* Codegen::genMember(MemberExpr* m) {
    if (int base = builtinBase(m)) return llvm::ConstantInt::get(intTy(), base);
    if (FieldDecl* sc = staticConst(m)) return genExpr(sc->initializer.get());
    if (m->object->kind == ExprKind::Ident) {
        const std::string& typeName = static_cast<IdentExpr*>(m->object.get())->name;
        if (!namedValues_.count(typeName)) {
            if (typeName == "System") {
                if (m->member == "username") return rt("nz_user_name", {});
                if (m->member == "userhome") return rt("nz_path_home", {});
                if (m->member == "userdir") return rt("nz_path_cwd", {});
            }
            if (typeName == "Platform") {
                if (m->member == "operatingSystem") return rt("nz_platform_operating_system", {});
                if (m->member == "operatingSystemVersion") return rt("nz_platform_operating_system_version", {});
                if (m->member == "isWindows") return rt("nz_platform_is_windows", {});
                if (m->member == "isLinux") return rt("nz_platform_is_linux", {});
                if (m->member == "isMacOS") return rt("nz_platform_is_macos", {});
            }
        }
    }
    // enum TypeName.Variant → constant integer (variant index)
    if (m->object->kind == ExprKind::Ident) {
        const std::string& typeName = static_cast<IdentExpr*>(m->object.get())->name;
        auto it = enumVariants_.find(typeName);
        if (it != enumVariants_.end()) {
            auto vit = it->second.find(m->member);
            if (vit != it->second.end()) {
                return llvm::ConstantInt::get(intTy(), vit->second);
            }
        }
    }
    llvm::Value* obj = genExpr(m->object.get());
    if (!obj) return nullptr;
    Type ot = typeOf(m->object.get());

    ClassInfo* ci = classOfType(ot);
    if (ci && ci->fields.count(m->member)) {
        llvm::Type* fty = nullptr;
        requireObject(obj);
        llvm::Value* addr = fieldAddr(obj, ci, m->member, nullptr, &fty);
        return builder_->CreateLoad(fty, addr, m->member);
    }
    if (m->member == "length") {
        if (ot.kind == TypeKind::String || (ot.kind != TypeKind::Array && obj->getType()->isPointerTy() &&
            ot.kind != TypeKind::Class && ot.kind != TypeKind::Struct))
            return callRuntime(module_->getFunction("nz_str_length"), {obj}, "slen");
        return callRuntime(module_->getFunction("nz_int_array_length"), {obj}, "len");
    }
    if (m->member == "isEmpty") {
        if (ot.kind == TypeKind::String || (ot.kind != TypeKind::Array && obj->getType()->isPointerTy() &&
            ot.kind != TypeKind::Class && ot.kind != TypeKind::Struct))
            return callRuntime(module_->getFunction("nz_str_is_empty"), {obj}, "str.empty");
        return callRuntime(module_->getFunction("nz_int_array_is_empty"), {obj}, "empty");
    }

    if (!ci) {
        if (ClassInfo* any = classWithField(m->member)) {
            llvm::Type* fty = nullptr;
            llvm::Value* addr = fieldAddr(obj, any, m->member, nullptr, &fty);
            return builder_->CreateLoad(fty, addr, m->member);
        }
    }
    return obj;
}

llvm::Value* Codegen::genConstruct(ConstructExpr* n) {
    ClassInfo* ci = findClass(n->typeName);
    if (ci && (!n->typeArgs.empty() || (ci->isTemplate && !ci->typeParams.empty()))) {
        std::vector<Type> args = n->typeArgs;
        if (!args.empty() || ci->typeParams.empty()) {
            ci = getOrSpecializeClass(n->typeName, args);
        }
    }
    if (!ci && n->typeName == "Thread") return genThread(n);
    if (!ci && n->typeName == "ThreadPool") {
        if (n->args.size() != 1)
            return codegenError(n->location, "ThreadPool(workers) expects exactly one worker count");
        return rt("nz_thread_pool_new", {coerceValue(genExpr(n->args[0].get()), intTy())});
    }
    if (!ci && n->typeName == "Lock") return rt("nz_lock_new", {});
    if (!ci && n->typeName == "Future") return genFuture(n);
    if (!ci) {
        llvm::Value* size = llvm::ConstantInt::get(llvm::Type::getInt64Ty(*context_), 32);
        return builder_->CreateCall(mallocFn_, {size}, "newobj");
    }

    // Structs: allocate, apply field defaults, then overwrite with positional args (if any).
    if (ci->isStruct) {
        // Allocate via malloc sized to the struct type
        llvm::DataLayout DL(module_.get());
        uint64_t sz = ci->st ? DL.getTypeAllocSize(ci->st) : 1;
        if (sz == 0) sz = 1;
        llvm::Value* bytes = llvm::ConstantInt::get(llvm::Type::getInt64Ty(*context_), sz);
        llvm::Value* obj = builder_->CreateCall(mallocFn_, {bytes}, "struct.obj");
        // Zero / default-init fields
        if (ci->fieldInit) builder_->CreateCall(ci->fieldInit, {obj});
        // Positional: Point(3, 6) → fields in declaration order
        if (!n->args.empty()) {
            size_t ai = 0;
            for (const auto& fname : ci->ownFieldOrder) {
                if (ai >= n->args.size()) break;
                auto it = ci->fields.find(fname);
                if (it == ci->fields.end()) { ++ai; continue; }
                llvm::Value* val = genExpr(n->args[ai].get());
                llvm::Value* addr = builder_->CreateStructGEP(ci->st, obj, it->second.index, fname + ".ptr");
                builder_->CreateStore(coerceValue(val, ci->elems[it->second.index]), addr);
                ++ai;
            }
        }
        return obj;
    }

    if (!ci->ctorFn) {
        llvm::Value* size = llvm::ConstantInt::get(llvm::Type::getInt64Ty(*context_), 32);
        return builder_->CreateCall(mallocFn_, {size}, "newobj");
    }

    auto buildArgs = [&](llvm::Function* fn, size_t skip) {
        std::vector<llvm::Value*> args;
        auto argIt = fn->arg_begin();
        std::advance(argIt, skip);
        const std::vector<Param>* ps = ci->ctor ? &ci->ctor->params : nullptr;
        for (size_t i = 0; argIt != fn->arg_end(); ++argIt, ++i) {
            llvm::Value* v = nullptr;
            if (i < n->args.size()) v = genExpr(n->args[i].get());
            else if (ps && i < ps->size() && (*ps)[i].defaultValue) v = genExpr((*ps)[i].defaultValue.get());
            args.push_back(v ? coerceValue(v, argIt->getType()) : zeroOf(argIt->getType()));
        }
        return args;
    };

    if (inInit_ && currentInfo_ && currentInfo_->base == n->typeName && namedValues_.count("this")) {
        std::vector<llvm::Value*> args{namedValues_["this"]};
        for (auto* a : buildArgs(ci->init, 1)) args.push_back(a);
        builder_->CreateCall(ci->init, args);
        return namedValues_["this"];
    }

    return builder_->CreateCall(ci->ctorFn, buildArgs(ci->ctorFn, 0), "newobj");
}

bool Codegen::isBuiltinClass(const std::string& n, const char* which) {
    return n == which && !findClass(n);
}

llvm::Value* Codegen::genThread(ConstructExpr* n) {
    FunctionDecl* decl = nullptr;
    if (!n->args.empty() && n->args[0]->kind == ExprKind::Ident) {
        auto it = freeFns_.find(static_cast<IdentExpr*>(n->args[0].get())->name);
        if (it != freeFns_.end() && !it->second.empty() && it->first != "main") decl = it->second[0];
    }
    if (!decl) return codegenError(n->location, "Thread(...) expects a top-level function as first argument");
    llvm::Function* target = functions_[decl->name];
    const size_t given = n->args.size() - 1;
    if (given > decl->params.size())
        return codegenError(n->location, "too many arguments for thread function '" + decl->name + "'");

    std::vector<llvm::Type*> tys;
    for (auto& a : target->args()) tys.push_back(a.getType());
    auto* envTy = llvm::StructType::get(*context_, tys);

    llvm::Function*& tramp = trampolines_[decl->name];
    if (!tramp) {
        auto saved = builder_->saveIP();
        tramp = llvm::Function::Create(llvm::FunctionType::get(voidTy(), {ptrTy()}, false),
                                       llvm::Function::InternalLinkage, "__nz_thread_" + decl->name, *module_);
        builder_->SetInsertPoint(llvm::BasicBlock::Create(*context_, "entry", tramp));
        std::vector<llvm::Value*> args;
        for (unsigned i = 0; i < tys.size(); ++i)
            args.push_back(builder_->CreateLoad(tys[i], builder_->CreateStructGEP(envTy, tramp->getArg(0), i)));
        builder_->CreateCall(target, args);
        builder_->CreateRetVoid();
        builder_->restoreIP(saved);
    }

    llvm::Constant* size = llvm::ConstantExpr::getSizeOf(envTy);
    llvm::Value* env = builder_->CreateCall(mallocFn_, {size}, "targs");
    for (unsigned i = 0; i < tys.size(); ++i) {
        llvm::Value* v = nullptr;
        if (i < given) v = genExpr(n->args[i + 1].get());
        else if (decl->params[i].defaultValue) v = genExpr(decl->params[i].defaultValue.get());
        else return codegenError(n->location, "missing argument for thread function '" + decl->name + "'");
        if (!v) return nullptr;
        builder_->CreateStore(coerceValue(v, tys[i]), builder_->CreateStructGEP(envTy, env, i));
    }
    return rt("nz_thread_new", {tramp, env});
}

llvm::Value* Codegen::genThreadPoolSubmit(MemberExpr* receiver, CallExpr* call) {
    if (call->args.empty() || call->args[0]->kind != ExprKind::Ident)
        return codegenError(call->location, "ThreadPool.submit(function, args...) expects a top-level function name first");
    const std::string& name = static_cast<IdentExpr*>(call->args[0].get())->name;
    auto it = freeFns_.find(name);
    if (it == freeFns_.end() || it->second.size() != 1 || name == "main")
        return codegenError(call->args[0]->location,
                            "ThreadPool.submit requires one unambiguous top-level function (overloads are not supported)");

    FunctionDecl* decl = it->second[0];
    if (decl->returnType.kind != TypeKind::Void)
        return codegenError(call->args[0]->location, "ThreadPool.submit task must return void");
    llvm::Function* target = functions_[decl->name];
    const size_t given = call->args.size() - 1;
    size_t required = 0;
    for (const Param& param : decl->params) if (!param.defaultValue) ++required;
    if (given < required || given > decl->params.size())
        return codegenError(call->location, "wrong number of arguments for ThreadPool task '" + name + "'");

    std::vector<llvm::Type*> types;
    for (llvm::Argument& arg : target->args()) types.push_back(arg.getType());
    auto* envType = llvm::StructType::get(*context_, types);

    llvm::Function*& trampoline = trampolines_[decl->name];
    if (!trampoline) {
        auto saved = builder_->saveIP();
        trampoline = llvm::Function::Create(llvm::FunctionType::get(voidTy(), {ptrTy()}, false),
                                             llvm::Function::InternalLinkage, "__nz_pool_" + decl->name, *module_);
        builder_->SetInsertPoint(llvm::BasicBlock::Create(*context_, "entry", trampoline));
        std::vector<llvm::Value*> args;
        for (unsigned i = 0; i < types.size(); ++i)
            args.push_back(builder_->CreateLoad(types[i], builder_->CreateStructGEP(envType, trampoline->getArg(0), i)));
        builder_->CreateCall(target, args);
        builder_->CreateRetVoid();
        builder_->restoreIP(saved);
    }

    llvm::Value* env = builder_->CreateCall(
        mallocFn_, {llvm::ConstantExpr::getSizeOf(envType)}, "pool.task.args");
    for (unsigned i = 0; i < types.size(); ++i) {
        llvm::Value* value = i < given ? genExpr(call->args[i + 1].get())
                                      : genExpr(decl->params[i].defaultValue.get());
        if (!value) return nullptr;
        builder_->CreateStore(coerceValue(value, types[i]), builder_->CreateStructGEP(envType, env, i));
    }
    return rt("nz_thread_pool_submit", {genExpr(receiver->object.get()), trampoline, env});
}

llvm::Value* Codegen::toFutureSlot(llvm::Value* v) {
    auto* i64 = llvm::Type::getInt64Ty(*context_);
    llvm::Type* ty = v->getType();
    if (ty->isPointerTy()) return builder_->CreatePtrToInt(v, i64);
    if (ty->isDoubleTy()) return builder_->CreateBitCast(v, i64);
    if (ty->isIntegerTy(1) || ty->isIntegerTy(8)) return builder_->CreateZExt(v, i64);
    return builder_->CreateSExt(v, i64);
}

llvm::Value* Codegen::fromFutureSlot(llvm::Value* slot, llvm::Type* ty) {
    if (ty->isPointerTy()) return builder_->CreateIntToPtr(slot, ty);
    if (ty->isDoubleTy()) return builder_->CreateBitCast(slot, ty);
    return builder_->CreateTrunc(slot, ty);
}

llvm::Value* Codegen::genFuture(ConstructExpr* n) {
    FunctionDecl* decl = nullptr;
    if (!n->args.empty() && n->args[0]->kind == ExprKind::Ident) {
        auto it = freeFns_.find(static_cast<IdentExpr*>(n->args[0].get())->name);
        if (it != freeFns_.end() && !it->second.empty() && it->first != "main") decl = it->second[0];
    }
    if (!decl) return codegenError(n->location, "Future<T>(...) expects a top-level function as first argument");
    if (n->typeArgs.size() != 1) return codegenError(n->location, "Future needs one type argument: Future<int>(function, args...)");
    llvm::Function* target = functions_[decl->name];
    if (target->getReturnType()->isVoidTy())
        return codegenError(n->location, "function '" + decl->name + "' returns nothing: use Thread for it");
    const size_t given = n->args.size() - 1;
    if (given > decl->params.size())
        return codegenError(n->location, "too many arguments for future function '" + decl->name + "'");
    llvm::Type* resTy = toLLVMType(n->typeArgs[0]);

    // environment: { future, arg0, arg1, ... }
    std::vector<llvm::Type*> tys{ptrTy()};
    for (auto& a : target->args()) tys.push_back(a.getType());
    auto* envTy = llvm::StructType::get(*context_, tys);

    std::string key = "future:" + decl->name + ":" + std::to_string((int)n->typeArgs[0].kind) + n->typeArgs[0].name;
    llvm::Function*& tramp = trampolines_[key];
    if (!tramp) {
        auto saved = builder_->saveIP();
        tramp = llvm::Function::Create(llvm::FunctionType::get(voidTy(), {ptrTy()}, false),
                                       llvm::Function::InternalLinkage, "__nz_future_" + decl->name, *module_);
        builder_->SetInsertPoint(llvm::BasicBlock::Create(*context_, "entry", tramp));
        llvm::Value* fut = builder_->CreateLoad(ptrTy(), builder_->CreateStructGEP(envTy, tramp->getArg(0), 0));
        std::vector<llvm::Value*> args;
        for (unsigned i = 1; i < tys.size(); ++i)
            args.push_back(builder_->CreateLoad(tys[i], builder_->CreateStructGEP(envTy, tramp->getArg(0), i)));
        llvm::Value* ret = builder_->CreateCall(target, args);
        rt("nz_future_set", {fut, toFutureSlot(coerceValue(ret, resTy))});
        builder_->CreateRetVoid();
        builder_->restoreIP(saved);
    }

    llvm::Value* fut = rt("nz_future_new", {});
    llvm::Constant* size = llvm::ConstantExpr::getSizeOf(envTy);
    llvm::Value* env = builder_->CreateCall(mallocFn_, {size}, "fargs");
    builder_->CreateStore(fut, builder_->CreateStructGEP(envTy, env, 0));
    for (unsigned i = 1; i < tys.size(); ++i) {
        llvm::Value* v = nullptr;
        if (i - 1 < given) v = genExpr(n->args[i].get());
        else if (decl->params[i - 1].defaultValue) v = genExpr(decl->params[i - 1].defaultValue.get());
        else return codegenError(n->location, "missing argument for future function '" + decl->name + "'");
        if (!v) return nullptr;
        builder_->CreateStore(coerceValue(v, tys[i]), builder_->CreateStructGEP(envTy, env, i));
    }
    rt("nz_future_run", {fut, tramp, env});
    return fut;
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
    if (phiTy->isPointerTy() && thenV && elseV && thenV->getType() != elseV->getType())
        phiTy = thenV->getType()->isPointerTy() ? elseV->getType() : thenV->getType();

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

} // namespace nz
