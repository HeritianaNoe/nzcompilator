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

// ------------------------------------------------------------
// Class model helpers
// ------------------------------------------------------------
Codegen::ClassInfo* Codegen::findClass(const std::string& name) {
    auto it = classes_.find(name);
    return it == classes_.end() ? nullptr : &it->second;
}

Codegen::ClassInfo* Codegen::classOfType(const Type& t) {
    if (t.name.empty()) return nullptr;
    if (!t.typeArgs.empty()) {
        if (ClassInfo* spec = getOrSpecializeClass(t.name, t.typeArgs))
            return spec;
    }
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
    // Classes need a vtable pointer at index 0. Structs are plain data — no vtable.
    if (!ci.isStruct && ci.elems.empty()) ci.elems.push_back(ptrTy());   // slot 0 = vtable pointer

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
    // Empty struct still needs at least one byte so LLVM accepts the type.
    if (ci.elems.empty()) ci.elems.push_back(llvm::Type::getInt8Ty(*context_));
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

llvm::Function* Codegen::findImpl(const std::string& cls, const std::string& method) {
    const auto hash = method.find('#');
    const std::string name = method.substr(0, hash);
    const std::string signature = hash == std::string::npos ? "" : method.substr(hash + 1);
    std::string cur = cls;
    int guard = 0;
    while (!cur.empty() && guard++ < 64) {
        ClassInfo* ci = findClass(cur);
        if (!ci) return nullptr;
        auto m = ci->methods.find(name);
        if (m != ci->methods.end()) {
            const MethodInfo& mi = m->second;
            if (signature.empty()) {
                if (mi.fn) return mi.fn;
            } else {
                if (mi.fn && mi.decl && mangleFunction(name, mi.decl->params) == signature) return mi.fn;
                for (size_t i = 0; i < mi.overloads.size() && i < mi.overloadFns.size(); ++i)
                    if (mi.overloadFns[i] && mangleFunction(name, mi.overloads[i]->params) == signature)
                        return mi.overloadFns[i];
            }
        }
        cur = ci->base;
    }
    return nullptr;
}

bool Codegen::isOverridden(const std::string& cls, const std::string& method, const std::string& signature) {
    for (auto& [n, ci] : classes_) {
        std::string cur = ci.base;
        int guard = 0;
        while (!cur.empty() && cur != cls && guard++ < 64) {
            ClassInfo* up = findClass(cur);
            cur = up ? up->base : "";
        }
        if (cur != cls) continue;                        // not a subclass of cls
        auto m = ci.methods.find(method);
        if (m == ci.methods.end()) continue;
        if (m->second.decl && mangleFunction(method, m->second.decl->params) == signature) return true;
        for (auto* od : m->second.overloads)
            if (mangleFunction(method, od->params) == signature) return true;
    }
    return false;
}

FunctionDecl* Codegen::pickOverload(const std::string& cls, const std::string& method, CallExpr* c) {
    FunctionDecl* bestDecl = nullptr;
    int best = -1;
    auto consider = [&](FunctionDecl* fd) {
        if (!fd || fd->isStatic) return;
        size_t required = 0;
        for (const auto& p : fd->params) if (!p.defaultValue) ++required;
        if (c->args.size() < required || c->args.size() > fd->params.size()) return;
        int score = 2 * static_cast<int>(fd->params.size() == c->args.size());
        for (size_t i = 0; i < c->args.size(); ++i) {
            const Type at = typeOf(c->args[i].get());
            const Type& pt = fd->params[i].type;
            if (at.kind == TypeKind::Unknown || pt.kind == TypeKind::Unknown || pt.kind == TypeKind::TypeParam) score += 1;
            else if (mangleType(at) == mangleType(pt)) score += 10;
            else if ((at.kind == TypeKind::Int || at.kind == TypeKind::Double) &&
                     (pt.kind == TypeKind::Int || pt.kind == TypeKind::Double)) score += (at.kind == pt.kind) ? 8 : 4;
            else {
                // a subclass argument fits a base-class parameter; the nearest base wins
                int depth = 0;
                ClassInfo* k = findClass(at.name);
                while (k && k->name != pt.name && depth < 64) { k = k->base.empty() ? nullptr : findClass(k->base); ++depth; }
                if (!k || depth >= 64) return;
                score += depth < 4 ? 8 - depth : 4;
            }
        }
        if (score > best) { best = score; bestDecl = fd; }   // ties keep the most derived
    };
    std::string cur = cls;
    int guard = 0;
    while (!cur.empty() && guard++ < 64) {
        ClassInfo* ci = findClass(cur);
        if (!ci) break;
        auto m = ci->methods.find(method);
        if (m != ci->methods.end()) {
            consider(m->second.decl);
            for (auto* od : m->second.overloads) consider(od);
        }
        cur = ci->base;
    }
    return bestDecl;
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
                ci.templateName = c->name;
                ci.typeParams = c->typeParams;
                ci.base = c->baseClass;
                ci.interfaces = c->interfaces;
                ci.isAbstract = c->isAbstract;
                ci.isTemplate = !c->typeParams.empty();
                ci.members = &c->members;
                classes_[c->name] = std::move(ci);
                break;
            }
            case DeclKind::Struct: {
                auto* s = static_cast<StructDecl*>(d.get());
                ClassInfo ci;
                ci.name = s->name;
                ci.templateName = s->name;
                ci.typeParams = s->typeParams;
                ci.isStruct = true;
                ci.isTemplate = !s->typeParams.empty();
                ci.members = &s->members;
                classes_[s->name] = std::move(ci);
                break;
            }
            case DeclKind::Enum: {
                auto* e = static_cast<EnumDecl*>(d.get());
                auto& table = enumVariants_[e->name];
                for (size_t i = 0; i < e->variants.size(); ++i) {
                    table[e->variants[i]] = static_cast<int>(i);
                }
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
            case DeclKind::Global:
                globals_.push_back(static_cast<GlobalDecl*>(d.get())->var.get());
                break;
            case DeclKind::Function: {
                auto* fn = static_cast<FunctionDecl*>(d.get());
                freeFns_[fn->name].push_back(fn);
                break;
            }
            default: break;
        }
    }

    // 1b. interface B extends A, C : B's table also answers for the methods of its parents
    {
        std::map<std::string, InterfaceDecl*> ifaceDecls;
        for (auto& d : unit.declarations)
            if (d->kind == DeclKind::Interface) ifaceDecls[static_cast<InterfaceDecl*>(d.get())->name] = static_cast<InterfaceDecl*>(d.get());
        std::function<void(InterfaceDecl*, InterfaceDecl*, int)> addParents = [&](InterfaceDecl* target, InterfaceDecl* cur, int depth) {
            if (depth > 32) return;
            for (const auto& pn : cur->parents) {
                auto it = ifaceDecls.find(pn);
                if (it == ifaceDecls.end()) continue;
                auto& tbl = ifaces_[target->name];
                for (auto* fd : methodsOf(it->second->members)) {
                    tbl.emplace(fd->name, fd);
                    registerSlot(fd->name);
                }
                addParents(target, it->second, depth + 1);
            }
        };
        for (auto& [n, decl] : ifaceDecls) addParents(decl, decl, 0);
    }

    // 2. Methods, constructors, vtable slots
    for (auto& [name, ci] : classes_) {
        for (auto* fd : methodsOf(*ci.members)) {
            auto it = ci.methods.find(fd->name);
            if (it == ci.methods.end()) {
                MethodInfo mi;
                mi.decl = fd;
                ci.methods[fd->name] = mi;
            } else {
                it->second.overloads.push_back(fd);
            }
            if (!fd->isStatic) {
                registerSlot(fd->name); // by name: interfaces, generics, toString
                registerSlot(fd->name + "#" + mangleFunction(fd->name, fd->params)); // by signature: overloads
            }
        }
        for (auto& m : *ci.members) {
            if (m->kind == DeclKind::Constructor) ci.ctor = static_cast<ConstructorDecl*>(m.get());
        }
    }

    // 3. Layouts (base class first) — skip generic templates
    for (auto& [name, ci] : classes_) {
        if (ci.isTemplate) continue;
        buildLayout(ci);
    }

    // 4. Declare every function before generating any body
    for (auto& [name, ci] : classes_) {
        if (ci.isTemplate) continue;
        declareClassFunctions(ci);
    }
    for (auto& [name, fns] : freeFns_) {
        if (name == "main") continue;
        for (auto* fn : fns) {
            if (!fn->typeParams.empty()) continue;
            std::vector<llvm::Type*> tys;
            for (auto& p : fn->params) tys.push_back(toLLVMType(p.type));
            auto* fty = llvm::FunctionType::get(toLLVMType(fn->returnType), tys, false);
            std::string mangled = (fns.size() == 1 || fn->isExtern) ? name : mangleFunction(name, fn->params);
            // `extern` declarations preserve the exact C symbol and external linkage.
            // Ordinary NZ functions remain internal and prefixed to avoid libc interposition.
            if (fn->isExtern) {
                if (module_->getFunction(name)) {
                    std::cerr << "Duplicate native extern symbol declaration: " << name << "\n";
                    failed_ = true;
                    continue;
                }
                functions_[mangled] = llvm::Function::Create(fty, llvm::Function::ExternalLinkage, name, *module_);
            } else {
                functions_[mangled] = llvm::Function::Create(fty, llvm::Function::InternalLinkage,
                                                          "nz_fn_" + mangled, *module_);
            }
        }
    }

    for (auto* g : globals_) {
        Type t = g->type;
        if (g->initializer && g->initializer->kind == ExprKind::ArrayLiteral && t.kind == TypeKind::Unknown) {
            auto* lit = static_cast<ArrayLiteralExpr*>(g->initializer.get());
            t = Type(TypeKind::Array);
            t.element = std::make_shared<Type>(lit->elements.empty() ? Type(TypeKind::Int) : typeOf(lit->elements[0].get()));
        } else if (g->initializer && t.kind == TypeKind::Unknown) {
            t = typeOf(g->initializer.get());
        }
        g->type = t;
        llvm::Type* ty = toLLVMType(t);
        globalValues_[g->name] = new llvm::GlobalVariable(*module_, ty, false, llvm::GlobalValue::InternalLinkage,
                                                          defaultOf(t, ty), "nzg." + g->name);
    }

    // 5. Vtables
    const unsigned nSlots = static_cast<unsigned>(slotNames_.size());
    auto* vtTy = llvm::ArrayType::get(ptrTy(), nSlots ? nSlots : 1);
    for (auto& [name, ci] : classes_) {
        if (ci.isStruct || ci.isTemplate) continue;
        std::vector<llvm::Constant*> entries(nSlots ? nSlots : 1,
            llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(ptrTy())));
        for (unsigned i = 0; i < nSlots; ++i) {
            if (llvm::Function* f = findImpl(name, slotNames_[i])) entries[i] = f;
        }
        ci.vtable = new llvm::GlobalVariable(*module_, vtTy, true, llvm::GlobalValue::InternalLinkage,
                                             llvm::ConstantArray::get(vtTy, entries), name + "_vtable");
    }

    // 6. Bodies
    for (auto& [name, ci] : classes_) {
        if (ci.isTemplate) continue;
        genClassBodies(ci);
    }
    for (auto& d : unit.declarations) genDecl(d.get());

    if (failed_) return false;

    std::string err;
    restoreLocationOnReturn();
    llvm::raw_string_ostream eos(err);
    if (llvm::verifyModule(*module_, &eos)) {
        std::cerr << "LLVM module verification failed:\n" << err << "\n";
        return false;
    }
    return true;
}

void Codegen::declareClassFunctions(ClassInfo& ci) {
    auto mk = [&](const std::string& n, llvm::FunctionType* t) {
        return llvm::Function::Create(t, llvm::Function::InternalLinkage, "nz_m_" + n, *module_);
    };
    for (auto& [mname, mi] : ci.methods) {
        if (mi.decl && mi.decl->body) {
            bool multi = !mi.overloads.empty();
            std::string suffix = multi ? mangleFunction(mname, mi.decl->params) : mname;
            mi.fn = mk(ci.name + "_" + suffix, methodType(mi.decl));
        }
        for (auto* od : mi.overloads) {
            if (!od->body) continue;
            std::string suffix = mangleFunction(mname, od->params);
            mi.overloadFns.push_back(mk(ci.name + "_" + suffix, methodType(od)));
        }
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
    for (auto* g : globals_) {
        if (currentInfo_ && currentInfo_->fields.count(g->name)) continue;
        namedValues_[g->name] = globalValues_[g->name];
        localTypes_[g->name] = g->type;
    }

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
        else builder_->CreateRet(zeroOf(rt));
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
    // Prefer mangled name when overloads exist for this function name
    std::string key = fn->name;
    auto fit = freeFns_.find(fn->name);
    if (fit != freeFns_.end() && fit->second.size() > 1)
        key = mangleFunction(fn->name, fn->params);
    auto it = functions_.find(key);
    if (it == functions_.end() || !fn->body) return;
    currentInfo_ = nullptr;
    beginFunction(it->second, fn->params, false);
    genStmt(fn->body.get());
    endFunction(it->second);
}

// Initializer of a top-level variable (the stored value is coerced to the variable's type).
void Codegen::genGlobalInit(VarDeclStmt* g) {
    if (!g || !g->initializer) return;
    auto it = globalValues_.find(g->name);
    if (it == globalValues_.end()) return;
    llvm::GlobalVariable* gv = it->second;
    llvm::Value* v = g->initializer->kind == ExprKind::ArrayLiteral
        ? genArrayLiteral(static_cast<ArrayLiteralExpr*>(g->initializer.get()),
                          g->type.element ? elemKindOf(*g->type.element) : -1, g->type.element.get())
        : genExpr(g->initializer.get());
    if (v) builder_->CreateStore(coerceValue(v, gv->getValueType()), gv);
}

// `mainFn` is the entry function the parser builds from the top-level statements of main.nz
// (a .nz program has no main()). It becomes the C entry point: int main(int argc, char** argv).
void Codegen::genMain(FunctionDecl* mainFn) {
    std::vector<llvm::Type*> mainParamTys = { llvm::Type::getInt32Ty(*context_), ptrTy() };  // C ABI: int argc, char** argv
    auto* fty = llvm::FunctionType::get(llvm::Type::getInt32Ty(*context_), mainParamTys, false);
    auto* llvmFn = llvm::Function::Create(fty, llvm::Function::ExternalLinkage, "main", *module_);
    functions_["main"] = llvmFn;
    currentInfo_ = nullptr;

    auto* entry = llvm::BasicBlock::Create(*context_, "entry", llvmFn);
    builder_->SetInsertPoint(entry);
    currentFn_ = llvmFn;
    namedValues_.clear();
    localTypes_.clear();
    for (auto* g : globals_) {
        if (currentInfo_ && currentInfo_->fields.count(g->name)) continue;
        namedValues_[g->name] = globalValues_[g->name];
        localTypes_[g->name] = g->type;
    }

    // Keep argc/argv for System.args() (nz.system)
    auto argIt = llvmFn->arg_begin();
    argIt->setName("argc");
    llvm::Value* argcVal = &*argIt;
    ++argIt;
    argIt->setName("argv");
    llvm::Value* argvVal = &*argIt;
    rt("nz_set_args", { argcVal, argvVal });

    // Initialize globals (imported files and constants of libraries). The top-level variables of
    // main.nz are initialized in place, in source order, by their GlobalInitStmt.
    for (auto* g : globals_)
        if (g->initializer && !g->initInPlace) genGlobalInit(g);

    // Top-level statements of main.nz
    if (mainFn->body) genStmt(mainFn->body.get());

    // Fall-through: wait for the threads, exit code 0
    if (!builder_->GetInsertBlock()->getTerminator()) {
        rt("nz_main_finish", {});
        builder_->CreateRet(llvm::ConstantInt::get(llvm::Type::getInt32Ty(*context_), 0));
    }
    currentFn_ = nullptr;
}

void Codegen::genClassBodies(ClassInfo& ci) {
    currentInfo_ = &ci;
    for (auto& [mname, mi] : ci.methods) {
        if (mi.fn && mi.decl && mi.decl->body) {
            beginFunction(mi.fn, mi.decl->params, !mi.decl->isStatic);
            genStmt(mi.decl->body.get());
            endFunction(mi.fn);
        }
        for (size_t i = 0; i < mi.overloads.size() && i < mi.overloadFns.size(); ++i) {
            auto* od = mi.overloads[i];
            auto* ofn = mi.overloadFns[i];
            if (!ofn || !od->body) continue;
            beginFunction(ofn, od->params, !od->isStatic);
            genStmt(od->body.get());
            endFunction(ofn);
        }
    }
    genFieldInit(ci);
    genInit(ci);
    genCtorWrapper(ci);
    currentInfo_ = nullptr;
}

void Codegen::genFieldInit(ClassInfo& ci) {
    beginFunction(ci.fieldInit, {}, true);
    if (!ci.base.empty()) {
        if (ClassInfo* b = findClass(ci.base))
            builder_->CreateCall(b->fieldInit, {namedValues_["this"]});
    }
    for (auto& fname : ci.ownFieldOrder) {
        auto& fi = ci.fields[fname];
        llvm::Value* v = fi.init ? genExpr(fi.init) : defaultOf(fi.type, ci.elems[fi.index]);
        llvm::Value* addr = fieldAddr(namedValues_["this"], &ci, fname, nullptr, nullptr);
        if (v && addr) builder_->CreateStore(coerceValue(v, ci.elems[fi.index]), addr);
    }
    endFunction(ci.fieldInit);
}

static bool isSuperCallStmt(Stmt* s, const std::string& base) {
    if (!s || s->kind != StmtKind::Expr || base.empty()) return false;
    auto* e = static_cast<ExprStmt*>(s)->expr.get();
    return e && e->kind == ExprKind::Construct && static_cast<ConstructExpr*>(e)->typeName == base;
}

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
    if (b && !explicitSuper) {
        // implicit super(): the base constructor has no parameter, or only defaulted ones
        bool callable = true;
        if (b->ctor) for (auto& p : b->ctor->params) if (!p.defaultValue) callable = false;
        if (callable) {
            std::vector<llvm::Value*> args{self};
            if (b->ctor) for (auto& p : b->ctor->params) {
                llvm::Type* pt = toLLVMType(p.type);
                llvm::Value* v = genExpr(p.defaultValue.get());
                args.push_back(v ? coerceValue(v, pt) : zeroOf(pt));
            }
            builder_->CreateCall(b->init, args);
        }
    }

    if (ci.ctor && ci.ctor->body) {
        inInit_ = true;
        genStmt(ci.ctor->body.get());
        inInit_ = false;
    }
    endFunction(ci.init);
}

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

} // namespace nz
