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

std::string Codegen::mangleType(const Type& t) {
    switch (t.kind) {
        case TypeKind::Int:    return "int";
        case TypeKind::Bool:   return "bool";
        case TypeKind::Double: return "double";
        case TypeKind::String: return "string";
        case TypeKind::Void:   return "void";
        case TypeKind::Array:
            return "arr_" + (t.element ? mangleType(*t.element) : "unk");
        case TypeKind::Class:
        case TypeKind::Struct:
        case TypeKind::Interface:
        case TypeKind::Generic: {
            std::string s = t.name.empty() ? "obj" : t.name;
            for (const auto& a : t.typeArgs) s += "_" + mangleType(a);
            return s;
        }
        case TypeKind::TypeParam:
            return "T_" + t.name;
        default:
            return "unk";
    }
}

std::string Codegen::mangleFunction(const std::string& name, const std::vector<Param>& params) {
    std::string s = name;
    for (const auto& p : params) {
        s += "__" + mangleType(p.type);
    }
    if (params.empty()) s += "__void";
    return s;
}


Type Codegen::substituteType(const Type& t, const std::unordered_map<std::string, Type>& subst) {
    if ((t.kind == TypeKind::TypeParam ||
         ((t.kind == TypeKind::Class || t.kind == TypeKind::Generic) && t.typeArgs.empty())) &&
        !t.name.empty()) {
        auto it = subst.find(t.name);
        if (it != subst.end()) return it->second;
        if (t.kind == TypeKind::TypeParam) return t;
    }
    Type out = t;
    if (t.element) {
        out.element = std::make_shared<Type>(substituteType(*t.element, subst));
    }
    if (!t.typeArgs.empty()) {
        out.typeArgs.clear();
        for (const auto& a : t.typeArgs)
            out.typeArgs.push_back(substituteType(a, subst));
    }
    return out;
}

std::unordered_map<std::string, Type> Codegen::buildSubst(
        const std::vector<std::string>& typeParams,
        const std::vector<Type>& typeArgs) {
    std::unordered_map<std::string, Type> subst;
    for (size_t i = 0; i < typeParams.size() && i < typeArgs.size(); ++i)
        subst[typeParams[i]] = typeArgs[i];
    return subst;
}

llvm::Function* Codegen::getOrSpecializeFreeFn(FunctionDecl* fn, const std::vector<Type>& concreteArgs) {
    if (!fn || fn->typeParams.empty()) {
        auto it = functions_.find(fn ? fn->name : "");
        return it != functions_.end() ? it->second : nullptr;
    }
    std::vector<Type> args = concreteArgs;
    if (args.size() != fn->typeParams.size()) return nullptr;
    std::string mangled = fn->name;
    for (const auto& a : args) mangled += "_" + mangleType(a);
    auto it = specializedFns_.find(mangled);
    if (it != specializedFns_.end()) return it->second;

    auto subst = buildSubst(fn->typeParams, args);
    Type retTy = substituteType(fn->returnType, subst);
    std::vector<llvm::Type*> paramTys;
    for (auto& p : fn->params)
        paramTys.push_back(toLLVMType(substituteType(p.type, subst)));
    auto* fty = llvm::FunctionType::get(toLLVMType(retTy), paramTys, false);
    llvm::Function* llvmFn = llvm::Function::Create(fty, llvm::Function::InternalLinkage, mangled, *module_);
    specializedFns_[mangled] = llvmFn;

    if (fn->body) {
        llvm::BasicBlock* entry = llvm::BasicBlock::Create(*context_, "entry", llvmFn);
        auto savedIP = builder_->saveIP();
        auto* savedFn = currentFn_;
        auto* savedInfo = currentInfo_;
        auto savedNamed = namedValues_;
        auto savedTypes = localTypes_;
        auto savedSubst = currentSubst_;
        const bool savedInInit = inInit_;

        currentFn_ = llvmFn;
        currentInfo_ = nullptr;
        currentSubst_ = subst;
        inInit_ = false;
        namedValues_.clear();
        localTypes_.clear();
        builder_->SetInsertPoint(entry);

        size_t idx = 0;
        for (auto& arg : llvmFn->args()) {
            if (idx < fn->params.size()) {
                arg.setName(fn->params[idx].name);
                llvm::AllocaInst* alloca = createEntryBlockAlloca(llvmFn, arg.getType(), fn->params[idx].name);
                builder_->CreateStore(&arg, alloca);
                namedValues_[fn->params[idx].name] = alloca;
                localTypes_[fn->params[idx].name] = substituteType(fn->params[idx].type, subst);
            }
            ++idx;
        }

        genStmt(fn->body.get());
        if (!builder_->GetInsertBlock()->getTerminator()) {
            if (retTy.kind == TypeKind::Void)
                builder_->CreateRetVoid();
            else
                builder_->CreateRet(nullOf(toLLVMType(retTy)));
        }

        currentFn_ = savedFn;
        currentInfo_ = savedInfo;
        currentSubst_ = std::move(savedSubst);
        inInit_ = savedInInit;
        namedValues_ = std::move(savedNamed);
        localTypes_ = std::move(savedTypes);
        builder_->restoreIP(savedIP);
    }
    return llvmFn;
}

llvm::FunctionType* Codegen::methodTypeSubst(FunctionDecl* fd,
                                             const std::unordered_map<std::string, Type>& subst) {
    std::vector<llvm::Type*> tys;
    if (!fd->isStatic) tys.push_back(ptrTy());
    for (auto& p : fd->params)
        tys.push_back(toLLVMType(substituteType(p.type, subst)));
    return llvm::FunctionType::get(toLLVMType(substituteType(fd->returnType, subst)), tys, false);
}

Codegen::ClassInfo* Codegen::getOrSpecializeClass(const std::string& templateName,
                                                   const std::vector<Type>& typeArgs) {
    ClassInfo* tmpl = findClass(templateName);
    if (!tmpl) return nullptr;
    if (typeArgs.empty() || tmpl->typeParams.empty()) return tmpl;

    std::vector<Type> concreteArgs;
    for (const auto& written : typeArgs) {
        // inside a generic body, `Set<T>()` means Set<the current T>
        const Type a = currentSubst_.empty() ? written : substituteType(written, currentSubst_);
        if (a.isGenericInst() || (a.kind == TypeKind::Generic && !a.typeArgs.empty())) {
            ClassInfo* nested = getOrSpecializeClass(a.name, a.typeArgs);
            Type ct(TypeKind::Class, nested ? nested->name : a.name);
            // Concrete specialization: do NOT keep original typeArgs (prevents infinite re-specialization / stack overflow).
            if (!nested) ct.typeArgs = a.typeArgs;
            concreteArgs.push_back(ct);
        } else if (a.kind == TypeKind::Array && a.element &&
                   (a.element->isGenericInst() || a.element->kind == TypeKind::TypeParam)) {
            Type arr(TypeKind::Array);
            Type elem = *a.element;
            if (elem.isGenericInst()) {
                ClassInfo* nested = getOrSpecializeClass(elem.name, elem.typeArgs);
                elem = Type(TypeKind::Class, nested ? nested->name : elem.name);
                if (!nested) elem.typeArgs = a.element->typeArgs;
            } else if (elem.kind == TypeKind::TypeParam && !currentSubst_.empty()) {
                elem = substituteType(elem, currentSubst_);
            }
            arr.element = std::make_shared<Type>(elem);
            concreteArgs.push_back(arr);
        } else {
            concreteArgs.push_back(a);
        }
    }

    std::string mangled = templateName;
    for (const auto& a : concreteArgs) mangled += "_" + mangleType(a);

    if (ClassInfo* existing = findClass(mangled)) return existing;

    ClassInfo ci;
    ci.name = mangled;
    ci.templateName = templateName;
    ci.typeParams = tmpl->typeParams;
    ci.typeArgs = concreteArgs;
    ci.base = tmpl->base;
    ci.interfaces = tmpl->interfaces;
    ci.isStruct = tmpl->isStruct;
    ci.isAbstract = tmpl->isAbstract;
    ci.isTemplate = false;
    ci.members = tmpl->members;
    ci.ctor = tmpl->ctor;

    auto subst = buildSubst(tmpl->typeParams, concreteArgs);

    for (auto& [mname, mi] : tmpl->methods) {
        MethodInfo smi;
        smi.decl = mi.decl;
        if (mi.decl && mi.decl->body) {
            auto* fty = methodTypeSubst(mi.decl, subst);
            smi.fn = llvm::Function::Create(fty, llvm::Function::InternalLinkage,
                                            mangled + "_" + mname, *module_);
            specializedMethods_[mangled + "_" + mname] = smi.fn;
        }
        ci.methods[mname] = smi;
        if (mi.decl && !mi.decl->isStatic) registerSlot(mname);
    }

    classes_[mangled] = std::move(ci);
    ClassInfo& specialized = classes_[mangled];

    auto savedSubst = currentSubst_;
    currentSubst_ = subst;
    buildLayout(specialized);
    for (auto& [fname, fi] : specialized.fields) {
        fi.type = substituteType(fi.type, subst);
        if (fi.index < specialized.elems.size())
            specialized.elems[fi.index] = toLLVMType(fi.type);
    }
    if (!specialized.elems.empty())
        specialized.st = llvm::StructType::create(*context_, specialized.elems, mangled);
    currentSubst_ = std::move(savedSubst);

    auto mk = [&](const std::string& n, llvm::FunctionType* ty) {
        return llvm::Function::Create(ty, llvm::Function::InternalLinkage, n, *module_);
    };
    specialized.fieldInit = mk(mangled + "_fieldinit",
        llvm::FunctionType::get(voidTy(), {ptrTy()}, false));
    {
        std::vector<llvm::Type*> initTys{ptrTy()};
        if (specialized.ctor) {
            for (auto& p : specialized.ctor->params)
                initTys.push_back(toLLVMType(substituteType(p.type, subst)));
        }
        specialized.init = mk(mangled + "_init",
            llvm::FunctionType::get(voidTy(), initTys, false));
        std::vector<llvm::Type*> ctorTys;
        if (specialized.ctor) {
            for (auto& p : specialized.ctor->params)
                ctorTys.push_back(toLLVMType(substituteType(p.type, subst)));
        }
        specialized.ctorFn = mk(mangled + "_ctor",
            llvm::FunctionType::get(ptrTy(), ctorTys, false));
    }

    specializeClassBodies(specialized);
    return &specialized;
}

void Codegen::specializeClassBodies(ClassInfo& ci) {
    if (ci.bodiesDone || ci.isTemplate) return;
    ci.bodiesDone = true;

    auto subst = buildSubst(ci.typeParams, ci.typeArgs);
    auto savedIP = builder_->saveIP();
    auto* savedFn = currentFn_;
    auto* savedInfo = currentInfo_;
    auto savedNamed = namedValues_;
    auto savedTypes = localTypes_;
    auto savedSubst = currentSubst_;
    const bool savedInInit = inInit_;

    currentInfo_ = &ci;
    currentSubst_ = subst;

    for (auto& [mname, mi] : ci.methods) {
        if (!mi.fn || !mi.decl || !mi.decl->body) continue;
        std::vector<Param> substParams;
        for (auto& p : mi.decl->params) {
            Param sp = p;
            sp.type = substituteType(p.type, subst);
            substParams.push_back(sp);
        }
        beginFunction(mi.fn, substParams, !mi.decl->isStatic);
        genStmt(mi.decl->body.get());
        endFunction(mi.fn);
    }

    genFieldInit(ci);
    genInit(ci);
    genCtorWrapper(ci);

    currentFn_ = savedFn;
    currentInfo_ = savedInfo;
    currentSubst_ = std::move(savedSubst);
    inInit_ = savedInInit;
    namedValues_ = std::move(savedNamed);
    localTypes_ = std::move(savedTypes);
    builder_->restoreIP(savedIP);
}

// 0 = 32-bit slot (int, bool), 1 = string, 2 = 64-bit slot (double, objects, arrays)

} // namespace nz
