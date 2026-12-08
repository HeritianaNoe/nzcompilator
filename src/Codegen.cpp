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
#include "Lexer.hpp"
#include "Parser.hpp"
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
    declare("nz_read_line", llvm::FunctionType::get(i8p, {}, false));
    declare("nz_int_array_new", llvm::FunctionType::get(ptrTy(), {}, false));
    declare("nz_int_array_push", llvm::FunctionType::get(voidT, {ptrTy(), i32}, false));
    declare("nz_int_array_length", llvm::FunctionType::get(i32, {ptrTy()}, false));
    declare("nz_int_array_is_empty", llvm::FunctionType::get(boolTy(), {ptrTy()}, false));
    declare("nz_int_array_get", llvm::FunctionType::get(i32, {ptrTy(), i32}, false));
    declare("nz_int_array_set", llvm::FunctionType::get(voidT, {ptrTy(), i32, i32}, false));
    declare("nz_int_array_remove", llvm::FunctionType::get(voidT, {ptrTy(), i32}, false));
    declare("nz_str_array_get", llvm::FunctionType::get(i8p, {ptrTy(), i32}, false));
    declare("nz_str_concat", llvm::FunctionType::get(i8p, {i8p, i8p}, false));
    declare("nz_str_from_int", llvm::FunctionType::get(i8p, {i32}, false));
    declare("nz_str_from_double", llvm::FunctionType::get(i8p, {doubleTy()}, false));
    declare("nz_str_from_bool", llvm::FunctionType::get(i8p, {boolTy()}, false));
    declare("nz_str_dup", llvm::FunctionType::get(i8p, {i8p}, false));
    declare("nz_str_array_new", llvm::FunctionType::get(ptrTy(), {}, false));
    declare("nz_str_array_push", llvm::FunctionType::get(voidT, {ptrTy(), i8p}, false));
    declare("nz_str_array_remove", llvm::FunctionType::get(voidT, {ptrTy(), i32}, false));
    declare("nz_str_array_length", llvm::FunctionType::get(i32, {ptrTy()}, false));
    declare("nz_retain", llvm::FunctionType::get(voidT, {ptrTy()}, false));
    declare("nz_release", llvm::FunctionType::get(voidT, {ptrTy()}, false));
    // exceptions
    declare("nz_try_push", llvm::FunctionType::get(ptrTy(), {}, false));
    declare("nz_str_array_set", llvm::FunctionType::get(voidT, {ptrTy(), i32, i8p}, false));
    declare("nz_str_equals", llvm::FunctionType::get(boolTy(), {i8p, i8p}, false));
    declare("nz_check_divisor", llvm::FunctionType::get(voidT, {i32}, false));
    declare("nz_int_to_base", llvm::FunctionType::get(i8p, {i32, i32}, false));
    declare("nz_file_write", llvm::FunctionType::get(voidT, {i8p, i8p, i32}, false));
    declare("nz_file_read", llvm::FunctionType::get(i8p, {i8p}, false));
    declare("nz_file_exists", llvm::FunctionType::get(boolTy(), {i8p}, false));
    declare("nz_try_end", llvm::FunctionType::get(voidT, {}, false));
    declare("nz_throw", llvm::FunctionType::get(voidT, {i8p}, false));
    declare("nz_caught_message", llvm::FunctionType::get(i8p, {}, false));
    // random (LCG)
    declare("nz_rand_seed", llvm::FunctionType::get(voidT, {i32}, false));
    declare("nz_rand", llvm::FunctionType::get(i32, {}, false));
    declare("nz_rand_double", llvm::FunctionType::get(doubleTy(), {}, false));
    declare("nz_rand_range", llvm::FunctionType::get(i32, {i32, i32}, false));
    // string methods
    declare("nz_str_length", llvm::FunctionType::get(i32, {i8p}, false));
    declare("nz_str_trim", llvm::FunctionType::get(i8p, {i8p}, false));
    declare("nz_str_is_empty", llvm::FunctionType::get(boolTy(), {i8p}, false));
    declare("nz_str_starts_with", llvm::FunctionType::get(boolTy(), {i8p, i8p}, false));
    declare("nz_str_ends_with", llvm::FunctionType::get(boolTy(), {i8p, i8p}, false));
    declare("nz_str_substring", llvm::FunctionType::get(i8p, {i8p, i32}, false));
    declare("nz_str_substring2", llvm::FunctionType::get(i8p, {i8p, i32, i32}, false));
    declare("nz_str_index_of", llvm::FunctionType::get(i32, {i8p, i8p}, false));
    declare("nz_str_last_index_of", llvm::FunctionType::get(i32, {i8p, i8p}, false));
    declare("nz_str_to_lower", llvm::FunctionType::get(i8p, {i8p}, false));
    declare("nz_str_to_upper", llvm::FunctionType::get(i8p, {i8p}, false));
    for (const char* n : {"nz_str_equals", "nz_str_is_empty", "nz_file_exists", "nz_str_starts_with",
                          "nz_str_ends_with", "nz_int_array_is_empty"})
        module_->getFunction(n)->addRetAttr(llvm::Attribute::ZExt);
    module_->getFunction("nz_str_from_bool")->addParamAttr(0, llvm::Attribute::ZExt);
    // parse / format
    declare("nz_parse_int", llvm::FunctionType::get(i32, {i8p}, false));
    declare("nz_parse_int_base", llvm::FunctionType::get(i32, {i8p, i32}, false));
    declare("nz_parse_double", llvm::FunctionType::get(doubleTy(), {i8p}, false));
    declare("nz_to_binary_string", llvm::FunctionType::get(i8p, {i32}, false));
    declare("nz_to_hex_string", llvm::FunctionType::get(i8p, {i32}, false));
    declare("nz_to_octal_string", llvm::FunctionType::get(i8p, {i32}, false));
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

static int arrayElemIsString(const Type& t) {
    if (t.kind != TypeKind::Array || !t.element) return -1;
    return t.element->kind == TypeKind::String ? 1 : 0;
}

// ------------------------------------------------------------
// Class model helpers
// ------------------------------------------------------------
Codegen::ClassInfo* Codegen::findClass(const std::string& name) {
    auto it = classes_.find(name);
    return it == classes_.end() ? nullptr : &it->second;
}

Codegen::ClassInfo* Codegen::classOfType(const Type& t) {
    if (t.name.empty()) return nullptr;
    return findClass(t.name);
}

void Codegen::registerSlot(const std::string& method) {
    if (slotIndex_.count(method)) return;
    slotIndex_[method] = static_cast<unsigned>(slotNames_.size());
    slotNames_.push_back(method);
}

static std::vector<FunctionDecl*> methodsOf(std::vector<DeclPtr>& members) {
    std::vector<FunctionDecl*> out;
    for (auto& m : members) {
        if (m->kind == DeclKind::Method || m->kind == DeclKind::Function)
            out.push_back(static_cast<FunctionDecl*>(m.get()));
    }
    return out;
}

// Struct layout: [vtable ptr][base fields...][own fields...]
void Codegen::buildLayout(ClassInfo& ci) {
    if (ci.layoutDone) return;
    ci.layoutDone = true;

    if (!ci.base.empty()) {
        if (ClassInfo* b = findClass(ci.base)) {
            buildLayout(*b);
            ci.elems = b->elems;
            ci.fields = b->fields;
        }
    }
    if (ci.elems.empty()) ci.elems.push_back(ptrTy());   // slot 0 = vtable pointer

    for (auto& m : *ci.members) {
        if (m->kind != DeclKind::Field) continue;
        auto* f = static_cast<FieldDecl*>(m.get());
        if (f->isStatic) continue;
        FieldInfo fi;
        fi.name = f->name;
        fi.type = f->type;
        fi.index = static_cast<unsigned>(ci.elems.size());
        fi.init = f->initializer.get();
        ci.elems.push_back(toLLVMType(f->type));
        ci.fields[f->name] = fi;
        ci.ownFieldOrder.push_back(f->name);
    }
    ci.st = llvm::StructType::create(*context_, ci.elems, ci.name);
}

bool Codegen::classHasField(ClassInfo* ci, const std::string& name) const {
    return ci && ci->fields.count(name) > 0;
}

Codegen::ClassInfo* Codegen::classWithField(const std::string& field) {
    for (auto& [n, ci] : classes_)
        if (ci.fields.count(field)) return &ci;
    return nullptr;
}

// Signature of `method` as seen from static type `cls` (class chain, then interfaces).
FunctionDecl* Codegen::findSig(const std::string& cls, const std::string& method) {
    std::string cur = cls;
    int guard = 0;
    while (!cur.empty() && guard++ < 64) {
        auto itI = ifaces_.find(cur);
        if (itI != ifaces_.end()) {
            auto m = itI->second.find(method);
            return m == itI->second.end() ? nullptr : m->second;
        }
        ClassInfo* ci = findClass(cur);
        if (!ci) return nullptr;
        auto m = ci->methods.find(method);
        if (m != ci->methods.end()) return m->second.decl;
        for (auto& in : ci->interfaces) {
            auto itJ = ifaces_.find(in);
            if (itJ != ifaces_.end()) {
                auto mm = itJ->second.find(method);
                if (mm != itJ->second.end()) return mm->second;
            }
        }
        cur = ci->base;
    }
    return nullptr;
}

FunctionDecl* Codegen::findSigAnywhere(const std::string& method) {
    for (auto& [n, ci] : classes_) {
        auto m = ci.methods.find(method);
        if (m != ci.methods.end()) return m->second.decl;
    }
    for (auto& [n, im] : ifaces_) {
        auto m = im.find(method);
        if (m != im.end()) return m->second;
    }
    return nullptr;
}

// Concrete implementation (with a body) of `method` for class `cls`, or null.
// An abstract declaration never yields a function: this is what used to leave
// an undefined `Animal_speak` symbol in the object file.
llvm::Function* Codegen::findImpl(const std::string& cls, const std::string& method) {
    std::string cur = cls;
    int guard = 0;
    while (!cur.empty() && guard++ < 64) {
        ClassInfo* ci = findClass(cur);
        if (!ci) return nullptr;
        auto m = ci->methods.find(method);
        if (m != ci->methods.end() && m->second.fn) return m->second.fn;
        cur = ci->base;
    }
    return nullptr;
}

llvm::FunctionType* Codegen::methodType(FunctionDecl* fd) {
    std::vector<llvm::Type*> tys;
    if (!fd->isStatic) tys.push_back(ptrTy());   // this
    for (auto& p : fd->params) tys.push_back(toLLVMType(p.type));
    return llvm::FunctionType::get(toLLVMType(fd->returnType), tys, false);
}

llvm::Value* Codegen::fieldAddr(llvm::Value* obj, ClassInfo* ci, const std::string& field,
                                Type* outType, llvm::Type** outLLVM) {
    if (!obj || !ci) return nullptr;
    auto it = ci->fields.find(field);
    if (it == ci->fields.end()) return nullptr;
    if (outType) *outType = it->second.type;
    if (outLLVM) *outLLVM = ci->elems[it->second.index];
    return builder_->CreateStructGEP(ci->st, obj, it->second.index, field + ".ptr");
}

// ------------------------------------------------------------
// Entry
// ------------------------------------------------------------
bool Codegen::generate(CompilationUnit& unit) {
    // 1. Collect declarations
    for (auto& d : unit.declarations) {
        switch (d->kind) {
            case DeclKind::Class: {
                auto* c = static_cast<ClassDecl*>(d.get());
                ClassInfo ci;
                ci.name = c->name;
                ci.base = c->baseClass;
                ci.interfaces = c->interfaces;
                ci.isAbstract = c->isAbstract;
                ci.members = &c->members;
                classes_[c->name] = std::move(ci);
                break;
            }
            case DeclKind::Struct: {
                auto* s = static_cast<StructDecl*>(d.get());
                ClassInfo ci;
                ci.name = s->name;
                ci.isStruct = true;
                ci.members = &s->members;
                classes_[s->name] = std::move(ci);
                break;
            }
            case DeclKind::Interface: {
                auto* i = static_cast<InterfaceDecl*>(d.get());
                auto& tbl = ifaces_[i->name];
                for (auto* fd : methodsOf(i->members)) {
                    tbl[fd->name] = fd;
                    registerSlot(fd->name);
                }
                break;
            }
            case DeclKind::Function: {
                auto* fn = static_cast<FunctionDecl*>(d.get());
                freeFns_[fn->name] = fn;
                break;
            }
            default: break;
        }
    }

    // 2. Methods, constructors, vtable slots
    for (auto& [name, ci] : classes_) {
        for (auto* fd : methodsOf(*ci.members)) {
            MethodInfo mi;
            mi.decl = fd;
            ci.methods[fd->name] = mi;
            if (!fd->isStatic) registerSlot(fd->name);
        }
        for (auto& m : *ci.members) {
            if (m->kind == DeclKind::Constructor) ci.ctor = static_cast<ConstructorDecl*>(m.get());
        }
    }

    // 3. Layouts (base class first)
    for (auto& [name, ci] : classes_) buildLayout(ci);

    // 4. Declare every function before generating any body
    for (auto& [name, ci] : classes_) declareClassFunctions(ci);
    for (auto& [name, fn] : freeFns_) {
        if (name == "main") continue;
        std::vector<llvm::Type*> tys;
        for (auto& p : fn->params) tys.push_back(toLLVMType(p.type));
        auto* fty = llvm::FunctionType::get(toLLVMType(fn->returnType), tys, false);
        functions_[name] = llvm::Function::Create(fty, llvm::Function::ExternalLinkage, name, *module_);
    }

    // 5. Vtables: one slot per method name; abstract / missing methods stay null
    const unsigned nSlots = static_cast<unsigned>(slotNames_.size());
    auto* vtTy = llvm::ArrayType::get(ptrTy(), nSlots ? nSlots : 1);
    for (auto& [name, ci] : classes_) {
        if (ci.isStruct) continue;
        std::vector<llvm::Constant*> entries(nSlots ? nSlots : 1,
            llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(ptrTy())));
        for (unsigned i = 0; i < nSlots; ++i) {
            if (llvm::Function* f = findImpl(name, slotNames_[i])) entries[i] = f;
        }
        ci.vtable = new llvm::GlobalVariable(*module_, vtTy, true, llvm::GlobalValue::InternalLinkage,
                                             llvm::ConstantArray::get(vtTy, entries), name + "_vtable");
    }

    // 6. Bodies
    for (auto& [name, ci] : classes_) genClassBodies(ci);
    for (auto& d : unit.declarations) genDecl(d.get());

    if (failed_) return false;

    std::string err;
    llvm::raw_string_ostream eos(err);
    if (llvm::verifyModule(*module_, &eos)) {
        std::cerr << "LLVM module verification failed:\n" << err << "\n";
        return false;
    }
    return true;
}

void Codegen::declareClassFunctions(ClassInfo& ci) {
    auto mk = [&](const std::string& n, llvm::FunctionType* t) {
        return llvm::Function::Create(t, llvm::Function::ExternalLinkage, n, *module_);
    };
    for (auto& [mname, mi] : ci.methods) {
        if (!mi.decl->body) continue;            // abstract / interface-style: no symbol
        mi.fn = mk(ci.name + "_" + mname, methodType(mi.decl));
    }
    std::vector<llvm::Type*> initTys{ptrTy()};
    std::vector<llvm::Type*> ctorTys;
    if (ci.ctor) {
        for (auto& p : ci.ctor->params) {
            initTys.push_back(toLLVMType(p.type));
            ctorTys.push_back(toLLVMType(p.type));
        }
    }
    ci.fieldInit = mk(ci.name + "_fieldinit", llvm::FunctionType::get(voidTy(), {ptrTy()}, false));
    ci.init      = mk(ci.name + "_init", llvm::FunctionType::get(voidTy(), initTys, false));
    ci.ctorFn    = mk(ci.name + "_ctor", llvm::FunctionType::get(ptrTy(), ctorTys, false));
}

void Codegen::beginFunction(llvm::Function* fn, const std::vector<Param>& params, bool hasThis) {
    auto* entry = llvm::BasicBlock::Create(*context_, "entry", fn);
    builder_->SetInsertPoint(entry);
    currentFn_ = fn;
    namedValues_.clear();
    localTypes_.clear();

    auto argIt = fn->arg_begin();
    if (hasThis) {
        argIt->setName("this");
        namedValues_["this"] = &*argIt;
        ++argIt;
    }
    for (size_t i = 0; i < params.size() && argIt != fn->arg_end(); ++i, ++argIt) {
        argIt->setName(params[i].name);
        auto* a = createEntryBlockAlloca(fn, argIt->getType(), params[i].name);
        builder_->CreateStore(&*argIt, a);
        namedValues_[params[i].name] = a;
        localTypes_[params[i].name] = params[i].type;
    }
}

void Codegen::endFunction(llvm::Function* fn) {
    if (!builder_->GetInsertBlock()->getTerminator()) {
        llvm::Type* rt = fn->getReturnType();
        if (rt->isVoidTy()) builder_->CreateRetVoid();
        else builder_->CreateRet(llvm::Constant::getNullValue(rt));
    }
    currentFn_ = nullptr;
}

void Codegen::genDecl(Decl* d) {
    if (!d) return;
    if (d->kind == DeclKind::Function) {
        auto* fn = static_cast<FunctionDecl*>(d);
        if (fn->name == "main") genMain(fn);
        else genFunction(fn);
    }
}

void Codegen::genFunction(FunctionDecl* fn) {
    auto it = functions_.find(fn->name);
    if (it == functions_.end() || !fn->body) return;
    currentInfo_ = nullptr;
    beginFunction(it->second, fn->params, false);
    genStmt(fn->body.get());
    endFunction(it->second);
}

void Codegen::genMain(FunctionDecl* mainFn) {
    auto* fty = llvm::FunctionType::get(intTy(), false);
    auto* llvmFn = llvm::Function::Create(fty, llvm::Function::ExternalLinkage, "main", *module_);
    functions_["main"] = llvmFn;
    currentInfo_ = nullptr;
    beginFunction(llvmFn, {}, false);
    if (mainFn->body) genStmt(mainFn->body.get());
    if (!builder_->GetInsertBlock()->getTerminator())
        builder_->CreateRet(llvm::ConstantInt::get(intTy(), 0));
    currentFn_ = nullptr;
}

void Codegen::genClassBodies(ClassInfo& ci) {
    currentInfo_ = &ci;
    for (auto& [mname, mi] : ci.methods) {
        if (!mi.fn) continue;
        beginFunction(mi.fn, mi.decl->params, !mi.decl->isStatic);
        genStmt(mi.decl->body.get());
        endFunction(mi.fn);
    }
    genFieldInit(ci);
    genInit(ci);
    genCtorWrapper(ci);
    currentInfo_ = nullptr;
}

// void C_fieldinit(this): base defaults first, then this class's default values.
void Codegen::genFieldInit(ClassInfo& ci) {
    beginFunction(ci.fieldInit, {}, true);
    if (!ci.base.empty()) {
        if (ClassInfo* b = findClass(ci.base))
            builder_->CreateCall(b->fieldInit, {namedValues_["this"]});
    }
    for (auto& fname : ci.ownFieldOrder) {
        auto& fi = ci.fields[fname];
        if (!fi.init) continue;            // default value: null / 0 (memory is zeroed)
        llvm::Value* v = genExpr(fi.init);
        llvm::Value* addr = fieldAddr(namedValues_["this"], &ci, fname, nullptr, nullptr);
        if (v && addr) builder_->CreateStore(coerceValue(v, ci.elems[fi.index]), addr);
    }
    endFunction(ci.fieldInit);
}

static bool isSuperCallStmt(Stmt* s, const std::string& base) {
    if (!s || s->kind != StmtKind::Expr || base.empty()) return false;
    auto* e = static_cast<ExprStmt*>(s)->expr.get();
    return e && e->kind == ExprKind::New && static_cast<NewExpr*>(e)->typeName == base;
}

// void C_init(this, params...): constructor body. `Base(args);` calls Base_init(this, args).
void Codegen::genInit(ClassInfo& ci) {
    static const std::vector<Param> none;
    const std::vector<Param>& params = ci.ctor ? ci.ctor->params : none;
    beginFunction(ci.init, params, true);
    llvm::Value* self = namedValues_["this"];

    ClassInfo* b = ci.base.empty() ? nullptr : findClass(ci.base);
    bool explicitSuper = false;
    if (ci.ctor && ci.ctor->body && ci.ctor->body->kind == StmtKind::Block) {
        for (auto& st : static_cast<BlockStmt*>(ci.ctor->body.get())->statements)
            if (isSuperCallStmt(st.get(), ci.base)) { explicitSuper = true; break; }
    }
    if (b && !explicitSuper && b->init->arg_size() == 1)
        builder_->CreateCall(b->init, {self});   // implicit super()

    if (ci.ctor && ci.ctor->body) {
        inInit_ = true;
        genStmt(ci.ctor->body.get());
        inInit_ = false;
    }
    endFunction(ci.init);
}

// ptr C_ctor(params...): allocate, zero, set vtable, default values, run constructor.
void Codegen::genCtorWrapper(ClassInfo& ci) {
    static const std::vector<Param> none;
    const std::vector<Param>& params = ci.ctor ? ci.ctor->params : none;
    beginFunction(ci.ctorFn, params, false);

    llvm::Constant* size = llvm::ConstantExpr::getSizeOf(ci.st);
    size = llvm::ConstantExpr::getTruncOrBitCast(size, llvm::Type::getInt64Ty(*context_));
    llvm::Value* obj = builder_->CreateCall(mallocFn_, {size}, "obj");
    builder_->CreateMemSet(obj, llvm::ConstantInt::get(llvm::Type::getInt8Ty(*context_), 0), size, llvm::MaybeAlign(8));
    if (ci.vtable) {
        llvm::Value* slot0 = builder_->CreateStructGEP(ci.st, obj, 0, "vtable.ptr");
        builder_->CreateStore(ci.vtable, slot0);
    }
    builder_->CreateCall(ci.fieldInit, {obj});
    std::vector<llvm::Value*> args{obj};
    for (auto& a : ci.ctorFn->args()) args.push_back(&a);
    builder_->CreateCall(ci.init, args);
    builder_->CreateRet(obj);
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
        case StmtKind::DoWhile: genDoWhile(static_cast<DoWhileStmt*>(s)); break;
        case StmtKind::For:     genFor(static_cast<ForStmt*>(s)); break;
        case StmtKind::Switch:  genSwitch(static_cast<SwitchStmt*>(s)); break;
        case StmtKind::Return:  genReturn(static_cast<ReturnStmt*>(s)); break;
        case StmtKind::Break:   genBreak(static_cast<BreakStmt*>(s)); break;
        case StmtKind::Continue:genContinue(static_cast<ContinueStmt*>(s)); break;
        case StmtKind::Try:     genTry(static_cast<TryStmt*>(s)); break;
        case StmtKind::Throw:   genThrow(static_cast<ThrowStmt*>(s)); break;
        default: break;
    }
}

void Codegen::genBlock(BlockStmt* b) {
    auto savedValues = namedValues_;       // block scope: inner names must not leak out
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
    llvm::Value* init = nullptr;
    if (v->initializer && v->initializer->kind == ExprKind::ArrayLiteral) {
        auto* lit = static_cast<ArrayLiteralExpr*>(v->initializer.get());
        if (type.kind == TypeKind::Unknown) {       // const a = [...];
            type = Type(TypeKind::Array);
            type.element = std::make_shared<Type>(
                lit->elements.empty() ? Type(TypeKind::Int) : typeOf(lit->elements[0].get()));
        }
        init = genArrayLiteral(lit, arrayElemIsString(type));
    } else if (v->initializer) {
        if (type.kind == TypeKind::Unknown) type = typeOf(v->initializer.get());
        init = genExpr(v->initializer.get());
    }
    llvm::Type* ty = (type.kind == TypeKind::Unknown && init) ? init->getType() : toLLVMType(type);
    auto* alloca = createEntryBlockAlloca(currentFn_, ty, v->name);
    if (init) init = coerceValue(init, ty);
    // Default value of every variable is null / 0
    builder_->CreateStore(init ? init : llvm::Constant::getNullValue(ty), alloca);
    namedValues_[v->name] = alloca;
    localTypes_[v->name] = type;
}

void Codegen::genDoWhile(DoWhileStmt* w) {
    auto* bodyBB  = llvm::BasicBlock::Create(*context_, "do.body", currentFn_);
    auto* condBB  = llvm::BasicBlock::Create(*context_, "do.cond", currentFn_);
    auto* afterBB = llvm::BasicBlock::Create(*context_, "do.after", currentFn_);

    loopStack_.push_back({condBB, afterBB, tryDepth_});  // continue → cond, break → after

    builder_->CreateBr(bodyBB);
    builder_->SetInsertPoint(bodyBB);
    genStmt(w->body.get());
    if (!builder_->GetInsertBlock()->getTerminator()) builder_->CreateBr(condBB);

    builder_->SetInsertPoint(condBB);
    llvm::Value* cond = toConditionI1(genExpr(w->condition.get()));
    if (!cond) cond = llvm::ConstantInt::getFalse(*context_);
    builder_->CreateCondBr(cond, bodyBB, afterBB);

    builder_->SetInsertPoint(afterBB);
    loopStack_.pop_back();
}

// switch: first matching case runs, then control leaves the switch (no fall-through).
void Codegen::genSwitch(SwitchStmt* sw) {
    llvm::Value* cond = genExpr(sw->condition.get());
    auto* endBB = llvm::BasicBlock::Create(*context_, "switch.end", currentFn_);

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
            eq = builder_->CreateCall(module_->getFunction("nz_str_equals"), {cond, v});
        else if (cond && v)
            eq = toConditionI1(emitBinaryOp(TokenType::EqEq, cond, v));
        if (!eq) eq = llvm::ConstantInt::getFalse(*context_);
        builder_->CreateCondBr(eq, bodies[i], nextBB);
        builder_->SetInsertPoint(nextBB);
    }
    builder_->CreateBr(defaultIdx >= 0 ? bodies[defaultIdx] : endBB);

    for (size_t i = 0; i < sw->cases.size(); ++i) {
        builder_->SetInsertPoint(bodies[i]);
        for (auto& st : sw->cases[i].body) genStmt(st.get());
        if (!builder_->GetInsertBlock()->getTerminator()) builder_->CreateBr(endBB);
    }
    builder_->SetInsertPoint(endBB);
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

    loopStack_.push_back({condBB, afterBB, tryDepth_});  // continue → cond, break → after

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
    loopStack_.pop_back();
}

void Codegen::genFor(ForStmt* f) {
    if (f->init) genStmt(f->init.get());

    auto* condBB  = llvm::BasicBlock::Create(*context_, "for.cond", currentFn_);
    auto* bodyBB  = llvm::BasicBlock::Create(*context_, "for.body", currentFn_);
    auto* incrBB  = llvm::BasicBlock::Create(*context_, "for.incr", currentFn_);
    auto* afterBB = llvm::BasicBlock::Create(*context_, "for.after", currentFn_);

    loopStack_.push_back({incrBB, afterBB, tryDepth_});  // continue → incr, break → after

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
    loopStack_.pop_back();
}

void Codegen::emitTryEnds(int count) {
    for (int i = 0; i < count; ++i)
        builder_->CreateCall(module_->getFunction("nz_try_end"), {});
}

void Codegen::genReturn(ReturnStmt* r) {
    llvm::Type* retTy = currentFn_->getReturnType();
    llvm::Value* v = r->value ? genExpr(r->value.get()) : nullptr;  // may throw: still inside try
    emitTryEnds(tryDepth_);
    if (retTy->isVoidTy()) {
        builder_->CreateRetVoid();
        return;
    }
    if (v) v = coerceValue(v, retTy);
    builder_->CreateRet(v && v->getType() == retTy ? v : llvm::Constant::getNullValue(retTy));
}

void Codegen::genBreak(BreakStmt* /*b*/) {
    if (loopStack_.empty()) return;
    emitTryEnds(tryDepth_ - loopStack_.back().tryDepth);
    builder_->CreateBr(loopStack_.back().breakBB);
}

void Codegen::genContinue(ContinueStmt* /*c*/) {
    if (loopStack_.empty()) return;
    emitTryEnds(tryDepth_ - loopStack_.back().tryDepth);
    builder_->CreateBr(loopStack_.back().continueBB);
}

void Codegen::genTry(TryStmt* t) {
    auto* tryBB   = llvm::BasicBlock::Create(*context_, "try.body", currentFn_);
    auto* catchBB = llvm::BasicBlock::Create(*context_, "try.catch", currentFn_);
    auto* afterBB = llvm::BasicBlock::Create(*context_, "try.after", currentFn_);

    llvm::Function* endFn = module_->getFunction("nz_try_end");
    llvm::Function* msgFn = module_->getFunction("nz_caught_message");

    const std::string triple = targetTriple_.empty() ? llvm::sys::getDefaultTargetTriple() : targetTriple_;
    const bool windows = llvm::Triple(triple).isOSWindows();
    std::vector<llvm::Type*> params{ptrTy()};
    if (windows) params.push_back(ptrTy());    // 2nd arg NULL: no SEH unwinding
    // mingw (bundled toolchain) and MSVC do not export the same symbol
    const char* setjmpName = llvm::Triple(triple).isWindowsGNUEnvironment() ? "__intrinsic_setjmpex" : "_setjmp";
    llvm::FunctionCallee setjmpFn = module_->getOrInsertFunction(
        setjmpName, llvm::FunctionType::get(intTy(), params, false));
    llvm::cast<llvm::Function>(setjmpFn.getCallee())->addFnAttr(llvm::Attribute::ReturnsTwice);
    // Locals changed inside `try` must survive longjmp: keep them in memory.
    currentFn_->addFnAttr(llvm::Attribute::NoInline);
    currentFn_->addFnAttr(llvm::Attribute::OptimizeNone);

    std::vector<llvm::Value*> args{builder_->CreateCall(module_->getFunction("nz_try_push"), {}, "jmpbuf")};
    if (windows) args.push_back(llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(ptrTy())));
    llvm::CallInst* code = builder_->CreateCall(setjmpFn, args, "trycode");
    code->addFnAttr(llvm::Attribute::ReturnsTwice);
    llvm::Value* isTry = builder_->CreateICmpEQ(code, llvm::ConstantInt::get(intTy(), 0), "istry");
    builder_->CreateCondBr(isTry, tryBB, catchBB);

    // --- try body ---
    builder_->SetInsertPoint(tryBB);
    ++tryDepth_;
    genStmt(t->body.get());
    --tryDepth_;
    if (!builder_->GetInsertBlock()->getTerminator()) {
        builder_->CreateCall(endFn, {});
        builder_->CreateBr(afterBB);
    }

    // --- catch body ---
    builder_->SetInsertPoint(catchBB);
    // bind catch variable to the exception message (string)
    llvm::Value* msg = builder_->CreateCall(msgFn, {}, "exmsg");
    llvm::AllocaInst* slot = createEntryBlockAlloca(currentFn_, i8PtrTy(), t->catchName);
    builder_->CreateStore(msg, slot);
    namedValues_[t->catchName] = slot;
    localTypes_[t->catchName] = Type(TypeKind::String);
    // pop frame after reading the message
    builder_->CreateCall(endFn, {});
    genStmt(t->catchBody.get());
    if (!builder_->GetInsertBlock()->getTerminator()) {
        builder_->CreateBr(afterBB);
    }

    builder_->SetInsertPoint(afterBB);
}

void Codegen::genThrow(ThrowStmt* t) {
    llvm::Value* msg = nullptr;
    if (t->value) {
        llvm::Value* v = genExpr(t->value.get());
        // convert to string if needed
        if (v) {
            llvm::Type* ty = v->getType();
            if (ty->isPointerTy()) {
                msg = v; // already i8* string
            } else if (ty->isIntegerTy(1)) {
                msg = builder_->CreateCall(module_->getFunction("nz_str_from_bool"), {v});
            } else if (ty->isIntegerTy()) {
                msg = builder_->CreateCall(module_->getFunction("nz_str_from_int"),
                                           {coerceValue(v, intTy())});
            } else if (ty->isFloatingPointTy()) {
                msg = builder_->CreateCall(module_->getFunction("nz_str_from_double"),
                                           {coerceValue(v, doubleTy())});
            } else {
                msg = getOrCreateString("(exception)");
            }
        }
    }
    if (!msg) msg = getOrCreateString("(exception)");
    builder_->CreateCall(module_->getFunction("nz_throw"), {msg});
    // unreachable after throw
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

// ------------------------------------------------------------
// Static types (just enough to pick fields / methods)
// ------------------------------------------------------------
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
            if (m->member == "length") return Type(TypeKind::Int);
            if (m->member == "isEmpty") return Type(TypeKind::Bool);
            return Type();
        }
        case ExprKind::Call: {
            auto* c = static_cast<CallExpr*>(e);
            if (c->callee->kind == ExprKind::Member) {
                auto* m = static_cast<MemberExpr*>(c->callee.get());
                Type ot = typeOf(m->object.get());
                if (ot.name.empty() && m->object->kind == ExprKind::Ident &&
                    findClass(static_cast<IdentExpr*>(m->object.get())->name))
                    ot.name = static_cast<IdentExpr*>(m->object.get())->name;
                if (!ot.name.empty()) {
                    if (FunctionDecl* sig = findSig(ot.name, m->member)) return sig->returnType;
                }
                if (m->member == "length") return Type(TypeKind::Int);
                if (m->member == "isEmpty") return Type(TypeKind::Bool);
                if (m->member == "substring" || m->member == "trim" || m->member == "toLowerCase" || m->member == "toUpperCase" ||
                    m->member == "toBinaryString" || m->member == "toHexString" || m->member == "toOctalString")
                    return Type(TypeKind::String);
                return Type();
            }
            if (c->callee->kind == ExprKind::Ident) {
                const std::string& fname = static_cast<IdentExpr*>(c->callee.get())->name;
                if (currentInfo_)
                    if (FunctionDecl* sig = findSig(currentInfo_->name, fname)) return sig->returnType;
                if (fname == "readLine") return Type(TypeKind::String);
                if (fname == "parseInt") return Type(TypeKind::Int);
                if (!freeFns_.count(fname) && (fname == "toString" || fname == "nzFileRead"))
                    return Type(TypeKind::String);
                auto it = freeFns_.find(static_cast<IdentExpr*>(c->callee.get())->name);
                if (it != freeFns_.end()) return it->second->returnType;
            }
            return Type();
        }
        case ExprKind::New:
            return Type(TypeKind::Class, static_cast<NewExpr*>(e)->typeName);
        case ExprKind::Index: {
            Type ot = typeOf(static_cast<IndexExpr*>(e)->object.get());
            if (ot.kind == TypeKind::Array && ot.element) return *ot.element;
            return Type();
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
llvm::Value* Codegen::genArrayLiteral(ArrayLiteralExpr* lit, int forceStr) {
    std::vector<llvm::Value*> elems;
    bool hasPtrElem = false;
    for (auto& el : lit->elements) {
        llvm::Value* v = genExpr(el.get());
        if (v) {
            if (v->getType()->isPointerTy()) hasPtrElem = true;
            elems.push_back(v);
        }
    }
    bool str = forceStr >= 0 ? forceStr == 1 : hasPtrElem;
    if (str) {
        llvm::Value* arr = builder_->CreateCall(module_->getFunction("nz_str_array_new"), {}, "strarr");
        auto* push = module_->getFunction("nz_str_array_push");
        for (auto* v : elems) builder_->CreateCall(push, {arr, coerceValue(v, i8PtrTy())});
        return arr;
    }
    llvm::Value* arr = builder_->CreateCall(module_->getFunction("nz_int_array_new"), {}, "intarr");
    auto* push = module_->getFunction("nz_int_array_push");
    for (auto* v : elems) builder_->CreateCall(push, {arr, coerceValue(v, intTy())});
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
        case ExprKind::New:      return genNew(static_cast<NewExpr*>(e));
        case ExprKind::Ternary:  return genTernary(static_cast<TernaryExpr*>(e));
        case ExprKind::This: {
            auto it = namedValues_.find("this");
            if (it != namedValues_.end()) return it->second;
            return llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(ptrTy()));
        }
        case ExprKind::Index: {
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

static std::vector<std::pair<bool, std::string>> splitInterpolation(const std::string& s) {
    std::vector<std::pair<bool, std::string>> parts;
    std::string cur;
    int depth = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        char ch = s[i];
        if (ch == '\\' && i + 1 < s.size()) {
            char n = s[++i];
            if (depth > 0) {                       // inside {expr}: \" and \' are plain quotes
                if (n != '"' && n != '\'') cur.push_back('\\');
                cur.push_back(n);
                continue;
            }
            switch (n) {
                case 'n': cur.push_back('\n'); break;
                case 't': cur.push_back('\t'); break;
                case 'r': cur.push_back('\r'); break;
                case '\\': case '"': case '\'': case '{': case '}': cur.push_back(n); break;
                default: cur.push_back('\\'); cur.push_back(n); break;
            }
            continue;
        }
        if (depth == 0) {
            if (ch == '{') {
                if (!cur.empty()) { parts.push_back({false, cur}); cur.clear(); }
                depth = 1;
            } else {
                cur.push_back(ch);
            }
        } else {
            if (ch == '{') { ++depth; cur.push_back(ch); }
            else if (ch == '}') {
                if (--depth == 0) { parts.push_back({true, cur}); cur.clear(); }
                else cur.push_back(ch);
            } else cur.push_back(ch);
        }
    }
    if (!cur.empty()) parts.push_back({depth == 0 ? false : false, (depth ? "{" : "") + cur});
    return parts;
}

llvm::Value* Codegen::toStringValue(llvm::Value* v) {
    if (!v) return nullptr;
    llvm::Type* t = v->getType();
    if (t->isIntegerTy(1)) return builder_->CreateCall(module_->getFunction("nz_str_from_bool"), {v});
    if (t->isIntegerTy())  return builder_->CreateCall(module_->getFunction("nz_str_from_int"), {coerceValue(v, intTy())});
    if (t->isFloatingPointTy()) return builder_->CreateCall(module_->getFunction("nz_str_from_double"), {coerceValue(v, doubleTy())});
    if (t->isPointerTy()) return v;
    return nullptr;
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
            auto concatFn = module_->getFunction("nz_str_concat");
            llvm::Value* result = nullptr;
            for (auto& [isExpr, text] : splitInterpolation(lit->value)) {
                llvm::Value* piece = nullptr;
                if (!isExpr) {
                    piece = getOrCreateString(text);
                } else {
                    // `{expr}`: any expression (name, field, this.x, a.b, call...)
                    std::string src = text;
                    ExprPtr ex;
                    try {
                        Lexer lx(src);
                        Parser ps(lx);
                        ex = ps.parseExpression();
                        if (!ps.atEnd()) ex = nullptr;   // e.g. JSON text, not an expression
                    } catch (...) { ex = nullptr; }
                    llvm::Value* v = ex ? genExpr(ex.get()) : nullptr;
                    piece = v ? toStringValue(v) : nullptr;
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
        return it->second;
    }
    // Implicit `this.field`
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
            lv.strElem = arrayElemIsString(typeOf(ix->object.get())) == 1;
            lv.ty = lv.strElem ? i8PtrTy() : intTy();
            return true;
        }
        default:
            return false;
    }
}

llvm::Value* Codegen::loadLValue(const LValue& lv) {
    if (lv.isIndex) {
        auto* fn = module_->getFunction(lv.strElem ? "nz_str_array_get" : "nz_int_array_get");
        return builder_->CreateCall(fn, {lv.arr, lv.idx});
    }
    return builder_->CreateLoad(lv.ty, lv.addr);
}

void Codegen::storeLValue(const LValue& lv, llvm::Value* v) {
    if (!v) return;
    if (lv.isIndex) {
        if (lv.strElem) {
            builder_->CreateCall(module_->getFunction("nz_str_array_set"), {lv.arr, lv.idx, v});
            return;
        }
        builder_->CreateCall(module_->getFunction("nz_int_array_set"), {lv.arr, lv.idx, coerceValue(v, intTy())});
        return;
    }
    builder_->CreateStore(coerceValue(v, lv.ty), lv.addr);
}

// ---- operators ------------------------------------------------------------
llvm::Value* Codegen::emitBinaryOp(TokenType op, llvm::Value* L, llvm::Value* R) {
    if (!L || !R) return nullptr;

    // String concatenation: "a" + "b", "n = " + 3
    if (op == TokenType::Plus && (L->getType()->isPointerTy() || R->getType()->isPointerTy())) {
        llvm::Value* a = toStringValue(L);
        llvm::Value* b = toStringValue(R);
        if (a && b) return builder_->CreateCall(module_->getFunction("nz_str_concat"), {a, b}, "cat");
    }

    if (L->getType() != R->getType()) {
        if (L->getType()->isFloatingPointTy() || R->getType()->isFloatingPointTy()) {
            if (L->getType()->isIntegerTy()) L = builder_->CreateSIToFP(L, doubleTy(), "sitofp.l");
            if (R->getType()->isIntegerTy()) R = builder_->CreateSIToFP(R, doubleTy(), "sitofp.r");
        } else if (L->getType()->isIntegerTy() && R->getType()->isIntegerTy()) {
            unsigned lw = L->getType()->getIntegerBitWidth();
            unsigned rw = R->getType()->getIntegerBitWidth();
            if (lw > rw) R = builder_->CreateSExtOrTrunc(R, L->getType(), "sext.r");
            else if (rw > lw) L = builder_->CreateSExtOrTrunc(L, R->getType(), "sext.l");
        }
    }

    const bool isFP = L->getType()->isFloatingPointTy();
    if (!isFP && (op == TokenType::Slash || op == TokenType::Percent) && L->getType()->isIntegerTy(32)) {
        builder_->CreateCall(module_->getFunction("nz_check_divisor"), {R});
        // INT_MIN / -1 traps on x86: do the operation on 64 bits
        auto* i64 = llvm::Type::getInt64Ty(*context_);
        llvm::Value* a = builder_->CreateSExt(L, i64);
        llvm::Value* b = builder_->CreateSExt(R, i64);
        llvm::Value* q = op == TokenType::Slash ? builder_->CreateSDiv(a, b) : builder_->CreateSRem(a, b);
        return builder_->CreateTrunc(q, intTy());
    }
    switch (op) {
        case TokenType::Plus:    return isFP ? builder_->CreateFAdd(L, R, "fadd") : builder_->CreateAdd(L, R, "add");
        case TokenType::Minus:   return isFP ? builder_->CreateFSub(L, R, "fsub") : builder_->CreateSub(L, R, "sub");
        case TokenType::Star:    return isFP ? builder_->CreateFMul(L, R, "fmul") : builder_->CreateMul(L, R, "mul");
        case TokenType::Slash:   return isFP ? builder_->CreateFDiv(L, R, "fdiv") : builder_->CreateSDiv(L, R, "div");
        case TokenType::Percent: return isFP ? builder_->CreateFRem(L, R, "frem") : builder_->CreateSRem(L, R, "rem");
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
    if ((b->op == TokenType::EqEq || b->op == TokenType::NotEq) && L && R &&
        L->getType()->isPointerTy() && R->getType()->isPointerTy() &&
        (typeOf(b->left.get()).kind == TypeKind::String || typeOf(b->right.get()).kind == TypeKind::String) &&
        typeOf(b->left.get()).kind != TypeKind::Null && typeOf(b->right.get()).kind != TypeKind::Null) {
        llvm::Value* eq = builder_->CreateCall(module_->getFunction("nz_str_equals"), {L, R}, "streq");
        return b->op == TokenType::EqEq ? eq : builder_->CreateNot(eq, "strne");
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
        default:
            return v;
    }
}

llvm::Value* Codegen::genAssign(AssignExpr* a) {
    LValue lv;
    if (!genLValue(a->target.get(), lv)) {
        return genExpr(a->value.get());
    }

    llvm::Value* rhs;
    if (a->value->kind == ExprKind::ArrayLiteral)
        rhs = genArrayLiteral(static_cast<ArrayLiteralExpr*>(a->value.get()),
                              arrayElemIsString(typeOf(a->target.get())));
    else
        rhs = genExpr(a->value.get());
    if (!rhs) return nullptr;

    // `+=`, `-=`, `*=`, `/=`, `%=`: read, combine, write back (the parser keeps the operator token)
    TokenType bop = TokenType::Assign;
    switch (a->location.type) {
        case TokenType::PlusEq:    bop = TokenType::Plus;    break;
        case TokenType::MinusEq:   bop = TokenType::Minus;   break;
        case TokenType::StarEq:    bop = TokenType::Star;    break;
        case TokenType::SlashEq:   bop = TokenType::Slash;   break;
        case TokenType::PercentEq: bop = TokenType::Percent; break;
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

// Virtual dispatch: obj -> vtable (slot 0) -> function pointer for this method name.
llvm::Value* Codegen::emitVirtualCall(llvm::Value* obj, FunctionDecl* sig, const std::string& method,
                                      std::vector<Expr*> argExprs) {
    std::vector<llvm::Value*> args{obj};
    for (size_t i = 0; i < sig->params.size(); ++i) {
        llvm::Value* v = nullptr;
        if (i < argExprs.size()) v = genExpr(argExprs[i]);
        else if (sig->params[i].defaultValue) v = genExpr(sig->params[i].defaultValue.get());
        llvm::Type* pt = toLLVMType(sig->params[i].type);
        args.push_back(v ? coerceValue(v, pt) : llvm::Constant::getNullValue(pt));
    }
    for (size_t i = sig->params.size(); i < argExprs.size(); ++i) genExpr(argExprs[i]);  // extra args: evaluate only

    llvm::FunctionType* fty = methodType(sig);
    unsigned slot = slotIndex_[method];
    llvm::Value* vt = builder_->CreateLoad(ptrTy(), obj, "vtable");
    llvm::Value* gep = builder_->CreateConstInBoundsGEP1_64(ptrTy(), vt, slot, "slot");
    llvm::Value* fp = builder_->CreateLoad(ptrTy(), gep, "fn");
    return builder_->CreateCall(fty, fp, args);
}

llvm::Value* Codegen::genCall(CallExpr* c) {
    if (c->callee->kind == ExprKind::Ident) {
        auto* id = static_cast<IdentExpr*>(c->callee.get());
        if (id->name == "write") {
            if (c->args.empty()) return nullptr;
            llvm::Value* first = genExpr(c->args[0].get());
            if (!first) return nullptr;
            auto* wfn = module_->getFunction("nz_write");
            if (first->getType()->isPointerTy())
                return builder_->CreateCall(wfn, {first});
            if (first->getType()->isIntegerTy(1))
                return builder_->CreateCall(wfn, {builder_->CreateCall(module_->getFunction("nz_str_from_bool"), {first})});
            if (first->getType()->isIntegerTy())
                return builder_->CreateCall(module_->getFunction("nz_write_int"), {coerceValue(first, intTy())});
            if (first->getType()->isFloatingPointTy())
                return builder_->CreateCall(wfn, {builder_->CreateCall(module_->getFunction("nz_str_from_double"),
                                                                       {coerceValue(first, doubleTy())})});
            return nullptr;
        }
        // Free builtin: toString(int) / toString(double) / toString(bool)
        if (id->name == "toString" && c->args.size() == 1 && !functions_.count("toString")) {
            FunctionDecl* own = currentInfo_ ? findSig(currentInfo_->name, "toString") : nullptr;
            if (!own || own->params.size() != 1) {
                llvm::Value* v = genExpr(c->args[0].get());
                return v ? toStringValue(v) : getOrCreateString("null");
            }
        }
        // toString(int, Base.Xxx)
        if (id->name == "toString" && c->args.size() == 2 && !functions_.count("toString")) {
            FunctionDecl* own = currentInfo_ ? findSig(currentInfo_->name, "toString") : nullptr;
            if (!own || own->params.size() != 2) {
                llvm::Value* v = genExpr(c->args[0].get());
                llvm::Value* base = genExpr(c->args[1].get());
                if (!v || !base || !v->getType()->isIntegerTy(32) || !base->getType()->isIntegerTy(32)) {
                    std::cerr << "error at line " << id->location.line
                              << ": toString(value, base) expects (int, Base.Bin|Oct|Dec|Hex)\n";
                    failed_ = true;
                    return getOrCreateString("");
                }
                return builder_->CreateCall(module_->getFunction("nz_int_to_base"), {v, base}, "radix");
            }
        }
        // Natives used by lib/io.nz
        if (id->name == "nzFileWrite" && c->args.size() == 3) {
            llvm::Value* p = genExpr(c->args[0].get());
            llvm::Value* t = genExpr(c->args[1].get());
            llvm::Value* m = coerceValue(genExpr(c->args[2].get()), intTy());
            return builder_->CreateCall(module_->getFunction("nz_file_write"), {p, t, m});
        }
        if ((id->name == "nzFileRead" || id->name == "nzFileExists") && c->args.size() == 1) {
            const char* rt = id->name == "nzFileRead" ? "nz_file_read" : "nz_file_exists";
            return builder_->CreateCall(module_->getFunction(rt), {genExpr(c->args[0].get())});
        }
        // Console input and strict integer parsing.
        if (id->name == "readLine" && c->args.empty())
            return builder_->CreateCall(module_->getFunction("nz_read_line"), {}, "line");
        if (id->name == "parseInt" && (c->args.size() == 1 || c->args.size() == 2)) {
            llvm::Value* str = coerceValue(genExpr(c->args[0].get()), i8PtrTy());
            if (c->args.size() == 1)
                return builder_->CreateCall(module_->getFunction("nz_parse_int"), {str}, "pint");
            llvm::Value* base = coerceValue(genExpr(c->args[1].get()), intTy());
            return builder_->CreateCall(module_->getFunction("nz_parse_int_base"), {str, base}, "pint.base");
        }
        if (id->name == "parseDouble" && c->args.size() >= 1) {
            llvm::Value* s = genExpr(c->args[0].get());
            return builder_->CreateCall(module_->getFunction("nz_parse_double"),
                                        {coerceValue(s, i8PtrTy())}, "pdbl");
        }
        // Method of the current class called without `this.`
        if (currentInfo_ && namedValues_.count("this") && !functions_.count(id->name)) {
            if (FunctionDecl* sig = findSig(currentInfo_->name, id->name); sig && !sig->isStatic) {
                std::vector<Expr*> as;
                for (auto& a : c->args) as.push_back(a.get());
                return emitVirtualCall(namedValues_["this"], sig, id->name, as);
            }
        }
    }

    if (c->callee->kind == ExprKind::Member) {
        auto* mem = static_cast<MemberExpr*>(c->callee.get());
        const std::string& method = mem->member;

        // Static call:  ClassName.method(...)
        if (mem->object->kind == ExprKind::Ident) {
            auto* oid = static_cast<IdentExpr*>(mem->object.get());
            // Built-in Math.random* / Math.seed → runtime LCG
            if (oid->name == "Math") {
                if (method == "seed" && c->args.size() >= 1) {
                    llvm::Value* s = coerceValue(genExpr(c->args[0].get()), intTy());
                    return builder_->CreateCall(module_->getFunction("nz_rand_seed"), {s});
                }
                if (method == "random" && c->args.empty()) {
                    return builder_->CreateCall(module_->getFunction("nz_rand_double"), {}, "rnd");
                }
                if (method == "randomInt" && c->args.empty()) {
                    return builder_->CreateCall(module_->getFunction("nz_rand"), {}, "rndi");
                }
                if (method == "randomRange" && c->args.size() >= 2) {
                    llvm::Value* lo = coerceValue(genExpr(c->args[0].get()), intTy());
                    llvm::Value* hi = coerceValue(genExpr(c->args[1].get()), intTy());
                    return builder_->CreateCall(module_->getFunction("nz_rand_range"), {lo, hi}, "rndr");
                }
            }
            if (!namedValues_.count(oid->name) && !(currentInfo_ && currentInfo_->fields.count(oid->name))) {
                if (ClassInfo* sc = findClass(oid->name)) {
                    auto m = sc->methods.find(method);
                    if (m != sc->methods.end() && m->second.fn && m->second.decl->isStatic) {
                        std::vector<llvm::Value*> args;
                        auto& ps = m->second.decl->params;
                        for (size_t i = 0; i < c->args.size() && i < ps.size(); ++i)
                            args.push_back(coerceValue(genExpr(c->args[i].get()), toLLVMType(ps[i].type)));
                        return builder_->CreateCall(m->second.fn, args);
                    }
                }
            }
        }

        Type ot = typeOf(mem->object.get());
        const bool userType = !ot.name.empty() && (findClass(ot.name) || ifaces_.count(ot.name));

        if (ot.kind != TypeKind::Array) {
            FunctionDecl* sig = userType ? findSig(ot.name, method) : findSigAnywhere(method);
            if (sig && !sig->isStatic) {
                llvm::Value* obj = genExpr(mem->object.get());
                if (obj) {
                    std::vector<Expr*> as;
                    for (auto& a : c->args) as.push_back(a.get());
                    return emitVirtualCall(obj, sig, method, as);
                }
            }
        }

        // Built-in String / Int / Double static helpers: String.valueOf, Int.toHexString, …
        if (mem->object->kind == ExprKind::Ident) {
            auto* oid = static_cast<IdentExpr*>(mem->object.get());
            const std::string& cls = oid->name;
            if ((cls == "Int" || cls == "Integer" || cls == "int") && c->args.size() >= 1) {
                if (method == "parseInt" && (c->args.size() == 1 || c->args.size() == 2)) {
                    llvm::Value* str = coerceValue(genExpr(c->args[0].get()), i8PtrTy());
                    if (c->args.size() == 1)
                        return builder_->CreateCall(module_->getFunction("nz_parse_int"), {str}, "pint");
                    llvm::Value* base = coerceValue(genExpr(c->args[1].get()), intTy());
                    return builder_->CreateCall(module_->getFunction("nz_parse_int_base"), {str, base}, "pint.base");
                }
                if (method == "toBinaryString") {
                    llvm::Value* v = coerceValue(genExpr(c->args[0].get()), intTy());
                    return builder_->CreateCall(module_->getFunction("nz_to_binary_string"), {v}, "bin");
                }
                if (method == "toHexString") {
                    llvm::Value* v = coerceValue(genExpr(c->args[0].get()), intTy());
                    return builder_->CreateCall(module_->getFunction("nz_to_hex_string"), {v}, "hex");
                }
                if (method == "toOctalString") {
                    llvm::Value* v = coerceValue(genExpr(c->args[0].get()), intTy());
                    return builder_->CreateCall(module_->getFunction("nz_to_octal_string"), {v}, "oct");
                }
            }
            if ((cls == "Double" || cls == "double") && method == "parseDouble" && c->args.size() >= 1) {
                llvm::Value* s = genExpr(c->args[0].get());
                return builder_->CreateCall(module_->getFunction("nz_parse_double"),
                                            {coerceValue(s, i8PtrTy())}, "pdbl");
            }
        }

        // Built-in array methods
        llvm::Value* obj = genExpr(mem->object.get());
        const int strArr = arrayElemIsString(ot);

        // String instance methods: s.startsWith(...), s.substring(...), …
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
            if (method == "startsWith" && c->args.size() >= 1)
                return builder_->CreateCall(module_->getFunction("nz_str_starts_with"), {obj, sarg(0)}, "sw");
            if (method == "endsWith" && c->args.size() >= 1)
                return builder_->CreateCall(module_->getFunction("nz_str_ends_with"), {obj, sarg(0)}, "ew");
            if (method == "substring") {
                if (c->args.size() >= 2)
                    return builder_->CreateCall(module_->getFunction("nz_str_substring2"),
                                                {obj, iarg(0), iarg(1)}, "sub");
                if (c->args.size() >= 1)
                    return builder_->CreateCall(module_->getFunction("nz_str_substring"),
                                                {obj, iarg(0)}, "sub");
            }
            if (method == "indexOf" && c->args.size() >= 1)
                return builder_->CreateCall(module_->getFunction("nz_str_index_of"), {obj, sarg(0)}, "idx");
            if (method == "lastIndexOf" && c->args.size() >= 1)
                return builder_->CreateCall(module_->getFunction("nz_str_last_index_of"), {obj, sarg(0)}, "lidx");
            if (method == "toLowerCase" && c->args.empty())
                return builder_->CreateCall(module_->getFunction("nz_str_to_lower"), {obj}, "low");
            if (method == "toUpperCase" && c->args.empty())
                return builder_->CreateCall(module_->getFunction("nz_str_to_upper"), {obj}, "up");
            if (method == "trim" && c->args.empty())
                return builder_->CreateCall(module_->getFunction("nz_str_trim"), {obj}, "trim");
            if (method == "isEmpty" && c->args.empty())
                return builder_->CreateCall(module_->getFunction("nz_str_is_empty"), {obj}, "str.empty");
            if (method == "length" && c->args.empty())
                return builder_->CreateCall(module_->getFunction("nz_str_length"), {obj}, "slen");
        }

        if (method == "push" && c->args.size() >= 1 && obj) {
            llvm::Value* val = genExpr(c->args[0].get());
            if (val) {
                bool asStr = strArr >= 0 ? strArr == 1 : val->getType()->isPointerTy();
                if (asStr)
                    return builder_->CreateCall(module_->getFunction("nz_str_array_push"), {obj, coerceValue(val, i8PtrTy())});
                return builder_->CreateCall(module_->getFunction("nz_int_array_push"), {obj, coerceValue(val, intTy())});
            }
        }
        if (method == "remove" && c->args.size() >= 1 && obj) {
            llvm::Value* idx = coerceValue(genExpr(c->args[0].get()), intTy());
            bool asStr = strArr == 1;
            if (asStr)
                return builder_->CreateCall(module_->getFunction("nz_str_array_remove"), {obj, idx});
            return builder_->CreateCall(module_->getFunction("nz_int_array_remove"), {obj, idx});
        }
        if (method == "length" && obj)
            return builder_->CreateCall(module_->getFunction("nz_int_array_length"), {obj});
        if (method == "isEmpty" && obj)
            return builder_->CreateCall(module_->getFunction("nz_int_array_is_empty"), {obj});

        return obj ? obj : llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(ptrTy()));
    }

    llvm::Value* callee = genExpr(c->callee.get());
    if (!callee) return nullptr;
    if (auto* f = llvm::dyn_cast<llvm::Function>(callee)) {
        std::vector<llvm::Value*> args;
        FunctionDecl* decl = nullptr;
        if (c->callee->kind == ExprKind::Ident) {
            auto it = freeFns_.find(static_cast<IdentExpr*>(c->callee.get())->name);
            if (it != freeFns_.end()) decl = it->second;
        }
        size_t i = 0;
        for (auto argIt = f->arg_begin(); argIt != f->arg_end(); ++argIt, ++i) {
            llvm::Value* v = nullptr;
            if (i < c->args.size()) v = genExpr(c->args[i].get());
            else if (decl && i < decl->params.size() && decl->params[i].defaultValue)
                v = genExpr(decl->params[i].defaultValue.get());
            args.push_back(v ? coerceValue(v, argIt->getType()) : llvm::Constant::getNullValue(argIt->getType()));
        }
        return builder_->CreateCall(f, args);
    }
    return nullptr;
}

llvm::Value* Codegen::genMember(MemberExpr* m) {
    if (int base = builtinBase(m)) return llvm::ConstantInt::get(intTy(), base);
    if (FieldDecl* sc = staticConst(m)) return genExpr(sc->initializer.get());
    llvm::Value* obj = genExpr(m->object.get());
    if (!obj) return nullptr;
    Type ot = typeOf(m->object.get());

    ClassInfo* ci = classOfType(ot);
    if (ci && ci->fields.count(m->member)) {
        llvm::Type* fty = nullptr;
        llvm::Value* addr = fieldAddr(obj, ci, m->member, nullptr, &fty);
        return builder_->CreateLoad(fty, addr, m->member);
    }
    if (m->member == "length") {
        if (ot.kind == TypeKind::String || (ot.kind != TypeKind::Array && obj->getType()->isPointerTy() &&
            ot.kind != TypeKind::Class && ot.kind != TypeKind::Struct))
            return builder_->CreateCall(module_->getFunction("nz_str_length"), {obj}, "slen");
        return builder_->CreateCall(module_->getFunction("nz_int_array_length"), {obj}, "len");
    }
    if (m->member == "isEmpty") {
        if (ot.kind == TypeKind::String || (ot.kind != TypeKind::Array && obj->getType()->isPointerTy() &&
            ot.kind != TypeKind::Class && ot.kind != TypeKind::Struct))
            return builder_->CreateCall(module_->getFunction("nz_str_is_empty"), {obj}, "str.empty");
        return builder_->CreateCall(module_->getFunction("nz_int_array_is_empty"), {obj}, "empty");
    }

    // Unknown static type: fall back to the first class that declares such a field
    if (!ci) {
        if (ClassInfo* any = classWithField(m->member)) {
            llvm::Type* fty = nullptr;
            llvm::Value* addr = fieldAddr(obj, any, m->member, nullptr, &fty);
            return builder_->CreateLoad(fty, addr, m->member);
        }
    }
    return obj;
}

llvm::Value* Codegen::genNew(NewExpr* n) {
    ClassInfo* ci = findClass(n->typeName);
    if (!ci) {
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
            args.push_back(v ? coerceValue(v, argIt->getType()) : llvm::Constant::getNullValue(argIt->getType()));
        }
        return args;
    };

    // `Base(args);` inside a constructor = call to the super constructor
    if (inInit_ && currentInfo_ && currentInfo_->base == n->typeName && namedValues_.count("this")) {
        std::vector<llvm::Value*> args{namedValues_["this"]};
        for (auto* a : buildArgs(ci->init, 1)) args.push_back(a);
        builder_->CreateCall(ci->init, args);
        return namedValues_["this"];
    }

    return builder_->CreateCall(ci->ctorFn, buildArgs(ci->ctorFn, 0), "newobj");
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
