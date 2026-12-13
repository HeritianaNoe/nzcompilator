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
#include "Lexer.hpp"
#include "Parser.hpp"
#include <iostream>
#include <functional>
#include <algorithm>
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
llvm::Type* Codegen::ptrTy()    { return llvm::PointerType::getUnqual(*context_); }  // opaque ptr (LLVM 15+)
llvm::Type* Codegen::i8PtrTy()  { return llvm::PointerType::getUnqual(*context_); }

Type Codegen::resolveType(const Type& t) {
    if (currentSubst_.empty()) return t;
    return substituteType(t, currentSubst_);
}

llvm::Type* Codegen::toLLVMType(const Type& t) {
    Type rt = resolveType(t);
    switch (rt.kind) {
        case TypeKind::Int:     return intTy();
        case TypeKind::Bool:    return llvm::Type::getInt8Ty(*context_);   // 0, 1, 2 = null
        case TypeKind::Double:  return doubleTy();
        case TypeKind::Void:    return voidTy();
        case TypeKind::String:  return i8PtrTy();   // C string for simplicity
        case TypeKind::Null:    return ptrTy();
        case TypeKind::Array:   return ptrTy();     // opaque pointer to heap array
        case TypeKind::Class:
        case TypeKind::Struct:
        case TypeKind::Interface:
        case TypeKind::Generic:
            return ptrTy();
        case TypeKind::TypeParam:
            return ptrTy();  // unresolved → ptr (should be substituted already)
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
    {
        auto* i8 = llvm::Type::getInt8Ty(*context_);
        auto* p = ptrTy();
        auto fty = [&](llvm::Type* r, std::vector<llvm::Type*> a) { return llvm::FunctionType::get(r, a, false); };
        declare("nz_check_int", fty(voidT, {i32}));
        declare("nz_check_double", fty(voidT, {doubleTy()}));
        declare("nz_check_bool", fty(voidT, {i8}))->addParamAttr(0, llvm::Attribute::ZExt);
        declare("nz_check_object", fty(voidT, {p}));
        declare("nz_str_from_nbool", fty(p, {i8}))->addParamAttr(0, llvm::Attribute::ZExt);
        declare("nz_str_or_null", fty(p, {p}));
        declare("nz_obj_to_string", fty(p, {p, i32}));
        declare("nz_int_array_pop", fty(i32, {p}));
        declare("nz_str_array_pop", fty(p, {p}));
        declare("nz_wide_array_new", fty(p, {}));
        declare("nz_wide_array_push", fty(voidT, {p, i64}));
        declare("nz_wide_array_get", fty(i64, {p, i32}));
        declare("nz_wide_array_set", fty(voidT, {p, i32, i64}));
        declare("nz_wide_array_remove", fty(voidT, {p, i32}));
        declare("nz_wide_array_pop", fty(i64, {p}));
        declare("nz_thread_new", fty(p, {p, p}));
        declare("nz_thread_start", fty(voidT, {p}));
        declare("nz_thread_wait", fty(voidT, {p}));
        declare("nz_thread_is_alive", fty(boolTy(), {p}))->addRetAttr(llvm::Attribute::ZExt);
        declare("nz_thread_sleep", fty(voidT, {i32}));
        declare("nz_threads_wait_all", fty(voidT, {}));
        declare("nz_lock_new", fty(p, {}));
        declare("nz_lock_lock", fty(voidT, {p}));
        declare("nz_lock_unlock", fty(voidT, {p}));
        declare("nz_now", fty(p, {}));
    }
    // exceptions
    declare("nz_try_push", llvm::FunctionType::get(ptrTy(), {}, false));
    declare("nz_str_array_set", llvm::FunctionType::get(voidT, {ptrTy(), i32, i8p}, false));
    declare("nz_str_equals", llvm::FunctionType::get(boolTy(), {i8p, i8p}, false));
    declare("nz_check_divisor", llvm::FunctionType::get(voidT, {i32}, false));
    declare("nz_int_to_base", llvm::FunctionType::get(i8p, {i32, i32}, false));
    declare("nz_file_write", llvm::FunctionType::get(voidT, {i8p, i8p, i32}, false));
    declare("nz_file_write_bytes", llvm::FunctionType::get(voidT, {i8p, ptrTy(), i32}, false));
    declare("nz_file_read_bytes", llvm::FunctionType::get(ptrTy(), {i8p}, false));
    declare("nz_file_size", llvm::FunctionType::get(i32, {i8p}, false));
    declare("nz_char_code", llvm::FunctionType::get(i32, {i8p, i32}, false));
    declare("nz_from_char_code", llvm::FunctionType::get(i8p, {i32}, false));
    declare("nz_file_read", llvm::FunctionType::get(i8p, {i8p}, false));
    declare("nz_file_exists", llvm::FunctionType::get(boolTy(), {i8p}, false));
    declare("nz_try_end", llvm::FunctionType::get(voidT, {}, false));
    declare("nz_throw", llvm::FunctionType::get(voidT, {i8p}, false));
    declare("nz_caught_message", llvm::FunctionType::get(i8p, {}, false));

    // Path extensions for nz.io
    declare("nz_path_normalize", llvm::FunctionType::get(i8p, {i8p}, false));
    declare("nz_path_join", llvm::FunctionType::get(i8p, {i8p, i8p}, false));
    declare("nz_path_parent", llvm::FunctionType::get(i8p, {i8p}, false));
    declare("nz_path_filename", llvm::FunctionType::get(i8p, {i8p}, false));
    declare("nz_path_is_absolute", llvm::FunctionType::get(boolTy(), {i8p}, false));
    declare("nz_path_is_file", llvm::FunctionType::get(boolTy(), {i8p}, false));
    declare("nz_path_is_dir", llvm::FunctionType::get(boolTy(), {i8p}, false));
    declare("nz_path_mkdir", llvm::FunctionType::get(boolTy(), {i8p, i32}, false));
    declare("nz_path_remove", llvm::FunctionType::get(boolTy(), {i8p, i32}, false));
    declare("nz_path_list_dir", llvm::FunctionType::get(ptrTy(), {i8p}, false));
    declare("nz_path_cwd", llvm::FunctionType::get(i8p, {}, false));
    declare("nz_path_absolute", llvm::FunctionType::get(i8p, {i8p}, false));
    declare("nz_path_copy", llvm::FunctionType::get(boolTy(), {i8p, i8p}, false));
    declare("nz_path_rename", llvm::FunctionType::get(boolTy(), {i8p, i8p}, false));
    declare("nz_path_home", llvm::FunctionType::get(i8p, {}, false));
    declare("nz_path_temp_dir", llvm::FunctionType::get(i8p, {}, false));

    // Process extensions for nz.io
    declare("nz_proc_spawn", llvm::FunctionType::get(i32, {i8p, ptrTy(), i8p}, false));
    declare("nz_proc_is_running", llvm::FunctionType::get(boolTy(), {i32}, false));
    declare("nz_proc_wait", llvm::FunctionType::get(i32, {i32}, false));
    declare("nz_proc_kill", llvm::FunctionType::get(boolTy(), {i32}, false));
    declare("nz_proc_exec", llvm::FunctionType::get(i32, {i8p, ptrTy(), i8p}, false));
    declare("nz_proc_last_stdout", llvm::FunctionType::get(i8p, {}, false));
    declare("nz_proc_last_stderr", llvm::FunctionType::get(i8p, {}, false));
    declare("nz_proc_get_env", llvm::FunctionType::get(i8p, {i8p}, false));
    declare("nz_proc_set_env", llvm::FunctionType::get(boolTy(), {i8p, i8p}, false));
    declare("nz_proc_current_pid", llvm::FunctionType::get(i32, {}, false));

    // HTTP socket transport extensions for nz.io
    declare("nz_http_listen", llvm::FunctionType::get(i32, {i8p, i32}, false));
    declare("nz_http_accept", llvm::FunctionType::get(i32, {i32}, false));
    declare("nz_http_peer_addr", llvm::FunctionType::get(i8p, {i32}, false));
    declare("nz_http_recv", llvm::FunctionType::get(i8p, {i32, i32}, false));
    declare("nz_http_send", llvm::FunctionType::get(voidT, {i32, i8p}, false));
    declare("nz_http_close", llvm::FunctionType::get(voidT, {i32}, false));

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
    declare("nz_str_index_of_from", llvm::FunctionType::get(i32, {i8p, i8p, i32}, false));
    declare("nz_str_last_index_of", llvm::FunctionType::get(i32, {i8p, i8p}, false));
    declare("nz_str_to_lower", llvm::FunctionType::get(i8p, {i8p}, false));
    declare("nz_str_to_upper", llvm::FunctionType::get(i8p, {i8p}, false));
    declare("nz_str_contains", llvm::FunctionType::get(boolTy(), {i8p, i8p}, false));
    declare("nz_str_replace", llvm::FunctionType::get(i8p, {i8p, i8p, i8p}, false));
    declare("nz_str_replace_all", llvm::FunctionType::get(i8p, {i8p, i8p, i8p}, false));
    declare("nz_str_split", llvm::FunctionType::get(ptrTy(), {i8p, i8p}, false));
    declare("nz_str_pad_left", llvm::FunctionType::get(i8p, {i8p, i32, i8p}, false));
    declare("nz_str_pad_right", llvm::FunctionType::get(i8p, {i8p, i32, i8p}, false));
    declare("nz_str_repeat", llvm::FunctionType::get(i8p, {i8p, i32}, false));
    declare("nz_str_join", llvm::FunctionType::get(i8p, {ptrTy(), i8p}, false));
    for (const char* n : {"nz_str_equals", "nz_str_is_empty", "nz_file_exists", "nz_str_starts_with",
                          "nz_str_ends_with", "nz_int_array_is_empty",
                          "nz_path_is_absolute", "nz_path_is_file", "nz_path_is_dir",
                          "nz_path_mkdir", "nz_path_remove", "nz_path_copy", "nz_path_rename",
                          "nz_proc_is_running", "nz_proc_kill", "nz_proc_set_env"})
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

static constexpr uint64_t kNullDoubleBits = 0x7FF8000000004E5AULL;   // reserved NaN payload
static bool isBoolTy(llvm::Type* t) { return t->isIntegerTy(1) || t->isIntegerTy(8); }

llvm::Value* Codegen::rt(const char* name, std::vector<llvm::Value*> args) {
    return builder_->CreateCall(module_->getFunction(name), args);
}

llvm::Constant* Codegen::nullOf(llvm::Type* t) {
    if (t->isIntegerTy(32)) return llvm::ConstantInt::get(*context_, llvm::APInt::getSignedMinValue(32));
    if (t->isIntegerTy(8))  return llvm::ConstantInt::get(t, 2);
    if (t->isDoubleTy())
        return llvm::ConstantFP::get(*context_, llvm::APFloat(llvm::APFloat::IEEEdouble(), llvm::APInt(64, kNullDoubleBits)));
    return llvm::Constant::getNullValue(t);
}

llvm::Value* Codegen::isNullValue(llvm::Value* v) {
    llvm::Type* t = v->getType();
    if (t->isIntegerTy(1)) return llvm::ConstantInt::getFalse(*context_);
    if (t->isDoubleTy()) {
        auto* i64 = llvm::Type::getInt64Ty(*context_);
        return builder_->CreateICmpEQ(builder_->CreateBitCast(v, i64), llvm::ConstantInt::get(i64, kNullDoubleBits));
    }
    if (t->isPointerTy()) return builder_->CreateIsNull(v);
    return builder_->CreateICmpEQ(v, nullOf(t));
}

llvm::Value* Codegen::requireValue(llvm::Value* v) {
    if (!v) return v;
    llvm::Type* t = v->getType();
    if (llvm::isa<llvm::ConstantInt>(v) && v != nullOf(t)) return v;   // non-null literal
    if (t->isIntegerTy(32)) rt("nz_check_int", {v});
    else if (t->isIntegerTy(8)) rt("nz_check_bool", {v});
    else if (t->isDoubleTy()) rt("nz_check_double", {v});
    return v;
}

llvm::Value* Codegen::requireObject(llvm::Value* obj) {
    if (obj && obj->getType()->isPointerTy()) rt("nz_check_object", {obj});
    return obj;
}

llvm::Value* Codegen::codegenError(const Token& at, const std::string& msg) {
    std::cerr << "error at line " << at.line << ": " << msg << "\n";
    failed_ = true;
    return nullptr;
}

llvm::Value* Codegen::toConditionI1(llvm::Value* val) {
    if (!val) return nullptr;
    llvm::Type* ty = val->getType();
    if (ty->isIntegerTy(1)) return val;
    if (ty->isIntegerTy()) {
        requireValue(val);
        return builder_->CreateICmpNE(val, llvm::ConstantInt::get(ty, 0), "tobool");
    }
    if (ty->isFloatingPointTy()) {
        requireValue(val);
        return builder_->CreateFCmpONE(val, llvm::ConstantFP::get(ty, 0.0), "tobool");
    }
    if (ty->isPointerTy()) return builder_->CreateIsNotNull(val, "tobool");
    return nullptr;
}

llvm::Value* Codegen::coerceValue(llvm::Value* val, llvm::Type* targetTy) {
    if (!val || !targetTy) return val;
    llvm::Type* srcTy = val->getType();
    if (srcTy == targetTy) return val;
    if (targetTy->isVoidTy()) return nullptr;

    // `null` assigned to int / double / bool
    if (llvm::isa<llvm::ConstantPointerNull>(val) && !targetTy->isPointerTy()) return nullOf(targetTy);
    if (srcTy->isPointerTy()) return val;

    if (srcTy->isIntegerTy(1) && !targetTy->isFloatingPointTy() && targetTy->isIntegerTy())
        return builder_->CreateZExt(val, targetTy, "boolext");
    if (targetTy->isIntegerTy(1)) return toConditionI1(val);
    if (targetTy->isPointerTy() && srcTy->isIntegerTy()) {
        llvm::Value* wide = srcTy->getIntegerBitWidth() < 64
            ? builder_->CreateZExt(val, llvm::Type::getInt64Ty(*context_), "box.zext")
            : val;
        return builder_->CreateIntToPtr(wide, targetTy, "box.int");
    }
    if (targetTy->isPointerTy() && srcTy->isFloatingPointTy()) {
        llvm::Value* bits = builder_->CreateBitCast(val, llvm::Type::getInt64Ty(*context_), "box.bits");
        return builder_->CreateIntToPtr(bits, targetTy, "box.dbl");
    }
    if (targetTy->isPointerTy()) return val;

    // Conversions keep null as null
    llvm::Value* wasNull = isNullValue(val);
    llvm::Value* out = nullptr;
    if (srcTy->isIntegerTy() && targetTy->isIntegerTy()) out = builder_->CreateZExtOrTrunc(val, targetTy);
    else if (srcTy->isIntegerTy()) out = builder_->CreateSIToFP(val, targetTy);
    else out = builder_->CreateFPToSI(val, targetTy);
    return builder_->CreateSelect(wasNull, nullOf(targetTy), out);
}

// ------------------------------------------------------------
// Generic monomorphization
// ------------------------------------------------------------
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
    for (const auto& a : typeArgs) {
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
static int elemKindOf(const Type& e) {
    if (e.kind == TypeKind::String) return 1;
    if (e.kind == TypeKind::Int || e.kind == TypeKind::Bool || e.kind == TypeKind::Unknown) return 0;
    return 2;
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
    for (auto& [name, fn] : freeFns_) {
        if (name == "main") continue;
        if (!fn->typeParams.empty()) continue;
        std::vector<llvm::Type*> tys;
        for (auto& p : fn->params) tys.push_back(toLLVMType(p.type));
        auto* fty = llvm::FunctionType::get(toLLVMType(fn->returnType), tys, false);
        functions_[name] = llvm::Function::Create(fty, llvm::Function::ExternalLinkage, name, *module_);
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
                                                          nullOf(ty), "nzg." + g->name);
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
        if (!mi.decl->body) continue;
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
        else builder_->CreateRet(nullOf(rt));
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
    for (auto* g : globals_) {
        if (!g->initializer) continue;
        llvm::GlobalVariable* gv = globalValues_[g->name];
        llvm::Value* v = g->initializer->kind == ExprKind::ArrayLiteral
            ? genArrayLiteral(static_cast<ArrayLiteralExpr*>(g->initializer.get()),
                              g->type.element ? elemKindOf(*g->type.element) : -1, g->type.element.get())
            : genExpr(g->initializer.get());
        if (v) builder_->CreateStore(coerceValue(v, gv->getValueType()), gv);
    }
    if (mainFn->body) genStmt(mainFn->body.get());
    if (!builder_->GetInsertBlock()->getTerminator()) rt("nz_threads_wait_all", {});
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

void Codegen::genFieldInit(ClassInfo& ci) {
    beginFunction(ci.fieldInit, {}, true);
    if (!ci.base.empty()) {
        if (ClassInfo* b = findClass(ci.base))
            builder_->CreateCall(b->fieldInit, {namedValues_["this"]});
    }
    for (auto& fname : ci.ownFieldOrder) {
        auto& fi = ci.fields[fname];
        llvm::Value* v = fi.init ? genExpr(fi.init) : nullOf(ci.elems[fi.index]);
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
    if (b && !explicitSuper && b->init->arg_size() == 1)
        builder_->CreateCall(b->init, {self});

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
    llvm::Value* init = nullptr;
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
    llvm::Type* ty = (type.kind == TypeKind::Unknown && init) ? init->getType() : toLLVMType(type);
    auto* alloca = createEntryBlockAlloca(currentFn_, ty, v->name);
    if (init) init = coerceValue(init, ty);
    builder_->CreateStore(init ? init : nullOf(ty), alloca);
    namedValues_[v->name] = alloca;
    localTypes_[v->name] = type;
}

void Codegen::genDoWhile(DoWhileStmt* w) {
    auto* bodyBB  = llvm::BasicBlock::Create(*context_, "do.body", currentFn_);
    auto* condBB  = llvm::BasicBlock::Create(*context_, "do.cond", currentFn_);
    auto* afterBB = llvm::BasicBlock::Create(*context_, "do.after", currentFn_);

    loopStack_.push_back({condBB, afterBB, tryDepth_});
    breakStack_.push_back({afterBB, tryDepth_});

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
    breakStack_.pop_back();
}

void Codegen::genSwitch(SwitchStmt* sw) {
    llvm::Value* cond = genExpr(sw->condition.get());
    auto* endBB = llvm::BasicBlock::Create(*context_, "switch.end", currentFn_);
    breakStack_.push_back({endBB, tryDepth_});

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

    loopStack_.push_back({condBB, afterBB, tryDepth_});
    breakStack_.push_back({afterBB, tryDepth_});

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
    breakStack_.pop_back();
}

void Codegen::genFor(ForStmt* f) {
    if (f->init) genStmt(f->init.get());

    auto* condBB  = llvm::BasicBlock::Create(*context_, "for.cond", currentFn_);
    auto* bodyBB  = llvm::BasicBlock::Create(*context_, "for.body", currentFn_);
    auto* incrBB  = llvm::BasicBlock::Create(*context_, "for.incr", currentFn_);
    auto* afterBB = llvm::BasicBlock::Create(*context_, "for.after", currentFn_);

    loopStack_.push_back({incrBB, afterBB, tryDepth_});
    breakStack_.push_back({afterBB, tryDepth_});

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
    breakStack_.pop_back();
}

void Codegen::emitTryEnds(int count) {
    for (int i = 0; i < count; ++i)
        builder_->CreateCall(module_->getFunction("nz_try_end"), {});
}

void Codegen::genReturn(ReturnStmt* r) {
    llvm::Type* retTy = currentFn_->getReturnType();
    llvm::Value* v = r->value ? genExpr(r->value.get()) : nullptr;
    emitTryEnds(tryDepth_);
    if (currentFn_->getName() == "main") {
        rt("nz_threads_wait_all", {});
        builder_->CreateRet(llvm::ConstantInt::get(intTy(), 0));
        return;
    }
    if (retTy->isVoidTy()) {
        builder_->CreateRetVoid();
        return;
    }
    if (v) v = coerceValue(v, retTy);
    builder_->CreateRet(v && v->getType() == retTy ? v : nullOf(retTy));
}

void Codegen::genBreak(BreakStmt* /*b*/) {
    if (breakStack_.empty()) return;
    emitTryEnds(tryDepth_ - breakStack_.back().tryDepth);
    builder_->CreateBr(breakStack_.back().breakBB);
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
    if (windows) params.push_back(ptrTy());
    const char* setjmpName = llvm::Triple(triple).isWindowsGNUEnvironment() ? "__intrinsic_setjmpex" : "_setjmp";
    llvm::FunctionCallee setjmpFn = module_->getOrInsertFunction(
        setjmpName, llvm::FunctionType::get(intTy(), params, false));
    llvm::cast<llvm::Function>(setjmpFn.getCallee())->addFnAttr(llvm::Attribute::ReturnsTwice);
    currentFn_->addFnAttr(llvm::Attribute::NoInline);
    currentFn_->addFnAttr(llvm::Attribute::OptimizeNone);

    std::vector<llvm::Value*> args{builder_->CreateCall(module_->getFunction("nz_try_push"), {}, "jmpbuf")};
    if (windows) args.push_back(llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(ptrTy())));
    llvm::CallInst* code = builder_->CreateCall(setjmpFn, args, "trycode");
    code->addFnAttr(llvm::Attribute::ReturnsTwice);
    llvm::Value* isTry = builder_->CreateICmpEQ(code, llvm::ConstantInt::get(intTy(), 0), "istry");
    builder_->CreateCondBr(isTry, tryBB, catchBB);

    builder_->SetInsertPoint(tryBB);
    ++tryDepth_;
    genStmt(t->body.get());
    --tryDepth_;
    if (!builder_->GetInsertBlock()->getTerminator()) {
        builder_->CreateCall(endFn, {});
        builder_->CreateBr(afterBB);
    }

    builder_->SetInsertPoint(catchBB);
    llvm::Value* msg = builder_->CreateCall(msgFn, {}, "exmsg");
    llvm::AllocaInst* slot = createEntryBlockAlloca(currentFn_, i8PtrTy(), t->catchName);
    builder_->CreateStore(msg, slot);
    namedValues_[t->catchName] = slot;
    localTypes_[t->catchName] = Type(TypeKind::String);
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
        if (v) {
            llvm::Type* ty = v->getType();
            if (ty->isPointerTy()) {
                msg = v;
            } else if (isBoolTy(ty)) {
                msg = toStringValue(v);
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
// Static types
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
                if (ot.kind == TypeKind::Array && ot.element && m->member == "pop") return *ot.element;
                if (m->member == "isAlive" && isBuiltinClass(ot.name, "Thread")) return Type(TypeKind::Bool);
                if (ot.name.empty() && m->object->kind == ExprKind::Ident &&
                    findClass(static_cast<IdentExpr*>(m->object.get())->name))
                    ot.name = static_cast<IdentExpr*>(m->object.get())->name;
                if (!ot.name.empty()) {
                    if (FunctionDecl* sig = findSig(ot.name, m->member)) {
                        if (!ot.typeArgs.empty() && sig->returnType.kind == TypeKind::TypeParam) {
                            std::vector<std::string> tparams;
                            if (ot.name == "List") tparams = {"T"};
                            else if (ot.name == "Map") tparams = {"K", "V"};
                            auto subst = buildSubst(tparams, ot.typeArgs);
                            return substituteType(sig->returnType, subst);
                        }
                        return sig->returnType;
                    }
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
                if (!freeFns_.count(fname) && (fname == "toString" || fname == "nzFileRead" ||
                    fname == "nzPathNormalize" || fname == "nzPathJoin" || fname == "nzPathParent" ||
                    fname == "nzPathFileName" || fname == "nzPathCwd" || fname == "nzPathAbsolute" ||
                    fname == "nzPathHome" || fname == "nzPathTempDir" ||
                    fname == "nzProcLastStdout" || fname == "nzProcLastStderr" ||
                    fname == "nzProcGetEnv" || fname == "nzHttpPeerAddr" || fname == "nzHttpRecv"))
                    return Type(TypeKind::String);
                if (!freeFns_.count(fname) && (fname == "nzPathIsAbsolute" || fname == "nzPathIsFile" ||
                    fname == "nzPathIsDir" || fname == "nzPathMkdir" || fname == "nzPathRemove" ||
                    fname == "nzPathCopy" || fname == "nzPathRename" ||
                    fname == "nzProcIsRunning" || fname == "nzProcKill" || fname == "nzProcSetEnv"))
                    return Type(TypeKind::Bool);
                if (!freeFns_.count(fname) && (fname == "nzProcSpawn" || fname == "nzProcWait" ||
                    fname == "nzProcExec" || fname == "nzProcCurrentPid" ||
                    fname == "nzHttpListen" || fname == "nzHttpAccept"))
                    return Type(TypeKind::Int);
                if (!freeFns_.count(fname) && fname == "nzPathListDir") {
                    Type arr(TypeKind::Array);
                    arr.element = std::make_shared<Type>(Type(TypeKind::String));
                    return arr;
                }
                auto it = freeFns_.find(static_cast<IdentExpr*>(c->callee.get())->name);
                if (it != freeFns_.end()) {
                    FunctionDecl* gfn = it->second;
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
            if (depth > 0) {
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
    if (!cur.empty() || depth > 0) parts.push_back({false, (depth ? "{" : "") + cur});
    return parts;
}

llvm::Value* Codegen::stringify(Expr* e, llvm::Value* v) {
    if (!v) return nullptr;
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
    if (t->isIntegerTy(1)) return builder_->CreateCall(module_->getFunction("nz_str_from_bool"), {v});
    if (t->isIntegerTy(8)) return rt("nz_str_from_nbool", {v});
    if (t->isIntegerTy())  return builder_->CreateCall(module_->getFunction("nz_str_from_int"), {coerceValue(v, intTy())});
    if (t->isFloatingPointTy()) return builder_->CreateCall(module_->getFunction("nz_str_from_double"), {coerceValue(v, doubleTy())});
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
            for (auto& [isExpr, text] : splitInterpolation(lit->value)) {
                llvm::Value* piece = nullptr;
                if (!isExpr) {
                    piece = getOrCreateString(text);
                } else {
                    std::string src = text;
                    ExprPtr ex;
                    try {
                        Lexer lx(src);
                        Parser ps(lx);
                        ex = ps.parseExpression();
                        if (!ps.atEnd()) ex = nullptr;
                    } catch (...) { ex = nullptr; }
                    llvm::Value* v = ex ? genExpr(ex.get()) : nullptr;
                    piece = v ? stringify(ex.get(), v) : nullptr;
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
        if (a && b) return builder_->CreateCall(module_->getFunction("nz_str_concat"), {a, b}, "cat");
    }

    const bool equality = op == TokenType::EqEq || op == TokenType::NotEq;
    if (llvm::isa<llvm::ConstantPointerNull>(L) && !R->getType()->isPointerTy())
        L = nullOf(R->getType()->isIntegerTy(1) ? llvm::Type::getInt8Ty(*context_) : R->getType());
    if (llvm::isa<llvm::ConstantPointerNull>(R) && !L->getType()->isPointerTy())
        R = nullOf(L->getType()->isIntegerTy(1) ? llvm::Type::getInt8Ty(*context_) : L->getType());
    if (!equality) { requireValue(L); requireValue(R); }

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
        llvm::Value* eq = builder_->CreateOr(builder_->CreateFCmpOEQ(L, R),
                                             builder_->CreateAnd(isNullValue(L), isNullValue(R)));
        return op == TokenType::EqEq ? eq : builder_->CreateNot(eq);
    }

    const bool isFP = L->getType()->isFloatingPointTy();
    if (!isFP && (op == TokenType::Slash || op == TokenType::Percent) && L->getType()->isIntegerTy(32)) {
        builder_->CreateCall(module_->getFunction("nz_check_divisor"), {R});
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
        case TokenType::BitOr: case TokenType::BitAnd: case TokenType::BitXor:
        case TokenType::Shl:   case TokenType::Shr: {
            if (isFP || !L->getType()->isIntegerTy() || !R->getType()->isIntegerTy()) {
                std::cerr << "error: bitwise/shift operators require integer operands\n";
                failed_ = true;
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
        llvm::Value* eq = builder_->CreateCall(module_->getFunction("nz_str_equals"), {L, R}, "streq");
        return b->op == TokenType::EqEq ? eq : builder_->CreateNot(eq, "strne");
    }
    return emitBinaryOp(b->op, L, R);
}

llvm::Value* Codegen::genUnary(UnaryExpr* u) {
    if (u->op == TokenType::PlusPlus || u->op == TokenType::MinusMinus) {
        LValue lv;
        if (!genLValue(u->operand.get(), lv)) return nullptr;
        llvm::Value* cur = requireValue(loadLValue(lv));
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
            requireValue(v);
            return v->getType()->isFloatingPointTy()
                ? builder_->CreateFNeg(v, "fneg")
                : builder_->CreateNeg(v, "neg");
        case TokenType::Not: {
            llvm::Value* b = toConditionI1(v);
            if (!b) return nullptr;
            return builder_->CreateNot(b, "lnot");
        }
        case TokenType::BitNot:
            requireValue(v);
            if (!v->getType()->isIntegerTy()) {
                std::cerr << "error at line " << u->location.line << ": '~' requires an integer operand\n";
                failed_ = true;
                return nullptr;
            }
            return builder_->CreateNot(v, "bnot");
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
        args.push_back(v ? coerceValue(v, pt) : nullOf(pt));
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
    std::vector<llvm::Value*> args;
    auto& ps = mi->decl->params;
    for (size_t i = 0; i < c->args.size() && i < ps.size(); ++i) {
        llvm::Value* v = genExpr(c->args[i].get());
        if (!v) return nullptr;
        args.push_back(coerceValue(v, toLLVMType(ps[i].type)));
    }
    return builder_->CreateCall(mi->fn, args);
}

llvm::Value* Codegen::genCall(CallExpr* c) {
    if (c->callee->kind == ExprKind::Ident) {
        auto* id = static_cast<IdentExpr*>(c->callee.get());
        if (id->name == "write") {
            if (c->args.empty()) return nullptr;
            llvm::Value* first = genExpr(c->args[0].get());
            if (!first) return nullptr;
            if (first->getType()->isIntegerTy(32)) return rt("nz_write_int", {first});
            llvm::Value* text = stringify(c->args[0].get(), first);
            return text ? rt("nz_write", {text}) : nullptr;
        }
        if (id->name == "nzNow" && c->args.empty()) return rt("nz_now", {});
        if (id->name == "toString" && c->args.size() == 1 && !functions_.count("toString")) {
            FunctionDecl* own = currentInfo_ ? findSig(currentInfo_->name, "toString") : nullptr;
            if (!own || own->params.size() != 1) {
                llvm::Value* v = genExpr(c->args[0].get());
                return v ? rt("nz_str_or_null", {stringify(c->args[0].get(), v)}) : getOrCreateString("null");
            }
        }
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
        // Natives used by lib/io.nz & lib/nz/io.nz
        if (id->name == "nzFileWrite" && c->args.size() == 3) {
            llvm::Value* p = genExpr(c->args[0].get());
            llvm::Value* t = genExpr(c->args[1].get());
            llvm::Value* m = coerceValue(genExpr(c->args[2].get()), intTy());
            return builder_->CreateCall(module_->getFunction("nz_file_write"), {p, t, m});
        }
        if ((id->name == "nzFileRead" || id->name == "nzFileExists") && c->args.size() == 1) {
            const char* rtName = id->name == "nzFileRead" ? "nz_file_read" : "nz_file_exists";
            return builder_->CreateCall(module_->getFunction(rtName), {genExpr(c->args[0].get())});
        }
        if (id->name == "nzFileWriteBytes" && c->args.size() == 3) {
            llvm::Value* p = genExpr(c->args[0].get());
            llvm::Value* a = genExpr(c->args[1].get());
            llvm::Value* m = coerceValue(genExpr(c->args[2].get()), intTy());
            return builder_->CreateCall(module_->getFunction("nz_file_write_bytes"), {p, a, m});
        }
        if (id->name == "nzFileReadBytes" && c->args.size() == 1) {
            return builder_->CreateCall(module_->getFunction("nz_file_read_bytes"),
                                        {genExpr(c->args[0].get())}, "bytes");
        }
        if (id->name == "nzFileSize" && c->args.size() == 1) {
            return builder_->CreateCall(module_->getFunction("nz_file_size"),
                                        {genExpr(c->args[0].get())}, "fsize");
        }
        if (id->name == "nzCharCode" && c->args.size() == 2) {
            return builder_->CreateCall(module_->getFunction("nz_char_code"),
                {genExpr(c->args[0].get()), coerceValue(genExpr(c->args[1].get()), intTy())}, "ccode");
        }
        if (id->name == "nzFromCharCode" && c->args.size() == 1) {
            return builder_->CreateCall(module_->getFunction("nz_from_char_code"),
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
        if (currentInfo_ && !functions_.count(id->name) && !namedValues_.count(id->name)) {
            if (MethodInfo* sm = findStaticMethod(currentInfo_, id->name))
                return emitStaticCall(sm, c);
        }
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

        if (mem->object->kind == ExprKind::Ident && static_cast<IdentExpr*>(mem->object.get())->name == "Thread" &&
            !namedValues_.count("Thread") && !findClass("Thread")) {
            if (method == "sleep" && c->args.size() == 1)
                return rt("nz_thread_sleep", {requireValue(coerceValue(genExpr(c->args[0].get()), intTy()))});
            return codegenError(mem->location, "unknown static method Thread." + method + " (use Thread.sleep(ms))");
        }
        {
            Type bt = typeOf(mem->object.get());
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
        }

        if (mem->object->kind == ExprKind::Ident) {
            auto* oid = static_cast<IdentExpr*>(mem->object.get());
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
            if (!sig) sig = findSigAnywhere(method);
            if (sig && !sig->isStatic) {
                llvm::Value* obj = genExpr(mem->object.get());
                if (obj) {
                    if (otCi && !otCi->isTemplate) {
                        auto mit = otCi->methods.find(method);
                        if (mit != otCi->methods.end() && mit->second.fn) {
                            std::vector<llvm::Value*> args{obj};
                            auto& ps = sig->params;
                            for (size_t i = 0; i < ps.size(); ++i) {
                                llvm::Value* v = nullptr;
                                if (i < c->args.size()) v = genExpr(c->args[i].get());
                                else if (ps[i].defaultValue) v = genExpr(ps[i].defaultValue.get());
                                Type pt = ps[i].type;
                                if (!otCi->typeArgs.empty() && !otCi->typeParams.empty()) {
                                    auto subst = buildSubst(otCi->typeParams, otCi->typeArgs);
                                    pt = substituteType(pt, subst);
                                }
                                args.push_back(v ? coerceValue(v, toLLVMType(pt)) : nullOf(toLLVMType(pt)));
                            }
                            return builder_->CreateCall(mit->second.fn, args);
                        }
                    }
                    std::vector<Expr*> as;
                    for (auto& a : c->args) as.push_back(a.get());
                    return emitVirtualCall(obj, sig, method, as);
                }
            }
        }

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
            if (method == "indexOf" && c->args.size() >= 2)
                return builder_->CreateCall(module_->getFunction("nz_str_index_of_from"), {obj, sarg(0), iarg(1)}, "idxf");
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
            if (method == "contains" && c->args.size() >= 1)
                return builder_->CreateCall(module_->getFunction("nz_str_contains"), {obj, sarg(0)}, "cont");
            if (method == "replace" && c->args.size() >= 2)
                return builder_->CreateCall(module_->getFunction("nz_str_replace"), {obj, sarg(0), sarg(1)}, "repl");
            if (method == "replaceAll" && c->args.size() >= 2)
                return builder_->CreateCall(module_->getFunction("nz_str_replace_all"), {obj, sarg(0), sarg(1)}, "repla");
            if (method == "split" && c->args.size() >= 1)
                return builder_->CreateCall(module_->getFunction("nz_str_split"), {obj, sarg(0)}, "split");
            if (method == "padLeft" && c->args.size() >= 1) {
                llvm::Value* pad = c->args.size() >= 2 ? sarg(1) : builder_->CreateGlobalStringPtr(" ");
                return builder_->CreateCall(module_->getFunction("nz_str_pad_left"), {obj, iarg(0), pad}, "padl");
            }
            if (method == "padRight" && c->args.size() >= 1) {
                llvm::Value* pad = c->args.size() >= 2 ? sarg(1) : builder_->CreateGlobalStringPtr(" ");
                return builder_->CreateCall(module_->getFunction("nz_str_pad_right"), {obj, iarg(0), pad}, "padr");
            }
            if (method == "repeat" && c->args.size() >= 1)
                return builder_->CreateCall(module_->getFunction("nz_str_repeat"), {obj, iarg(0)}, "rep");
        }

        const Type elem = (ot.kind == TypeKind::Array && ot.element) ? *ot.element : Type();
        (void)strArr;
        if ((method == "add" || method == "push") && c->args.size() == 1 && obj) {
            llvm::Value* val;
            if (c->args[0]->kind == ExprKind::ArrayLiteral && elem.kind == TypeKind::Array && elem.element)
                val = genArrayLiteral(static_cast<ArrayLiteralExpr*>(c->args[0].get()),
                                      elemKindOf(*elem.element), elem.element.get());
            else
                val = genExpr(c->args[0].get());
            if (val) return arrayPush(obj, val, elem);
        }
        if (method == "pop" && c->args.empty() && obj) {
            if (elemKindOf(elem) == 1) return rt("nz_str_array_pop", {obj});
            if (elemKindOf(elem) == 2) {
                llvm::Value* w = rt("nz_wide_array_pop", {obj});
                llvm::Type* t = toLLVMType(elem);
                return t->isPointerTy() ? builder_->CreateIntToPtr(w, t) : builder_->CreateBitCast(w, t);
            }
            llvm::Value* v = rt("nz_int_array_pop", {obj});
            return elem.kind == TypeKind::Bool ? builder_->CreateTrunc(v, llvm::Type::getInt8Ty(*context_)) : v;
        }
        if (method == "remove" && c->args.size() >= 1 && obj) {
            llvm::Value* idx = coerceValue(genExpr(c->args[0].get()), intTy());
            const int k = elemKindOf(elem);
            return rt(k == 1 ? "nz_str_array_remove" : k == 2 ? "nz_wide_array_remove" : "nz_int_array_remove", {obj, idx});
        }
        if (method == "length" && obj)
            return builder_->CreateCall(module_->getFunction("nz_int_array_length"), {obj});
        if (method == "isEmpty" && obj)
            return builder_->CreateCall(module_->getFunction("nz_int_array_is_empty"), {obj});

        return obj ? obj : llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(ptrTy()));
    }

    if (c->callee->kind == ExprKind::Ident) {
        auto* id = static_cast<IdentExpr*>(c->callee.get());
        auto fit = freeFns_.find(id->name);
        if (fit != freeFns_.end() && !fit->second->typeParams.empty()) {
            FunctionDecl* gfn = fit->second;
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
                args.push_back(v ? coerceValue(v, argIt->getType()) : nullOf(argIt->getType()));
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
            if (it != freeFns_.end()) decl = it->second;
        }
        size_t i = 0;
        for (auto argIt = f->arg_begin(); argIt != f->arg_end(); ++argIt, ++i) {
            llvm::Value* v = nullptr;
            if (i < c->args.size()) v = genExpr(c->args[i].get());
            else if (decl && i < decl->params.size() && decl->params[i].defaultValue)
                v = genExpr(decl->params[i].defaultValue.get());
            args.push_back(v ? coerceValue(v, argIt->getType()) : nullOf(argIt->getType()));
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
        requireObject(obj);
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
    if (!ci && n->typeName == "Lock") return rt("nz_lock_new", {});
    if (!ci) {
        llvm::Value* size = llvm::ConstantInt::get(llvm::Type::getInt64Ty(*context_), 32);
        return builder_->CreateCall(mallocFn_, {size}, "newobj");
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
            args.push_back(v ? coerceValue(v, argIt->getType()) : nullOf(argIt->getType()));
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
        if (it != freeFns_.end() && it->first != "main") decl = it->second;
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
