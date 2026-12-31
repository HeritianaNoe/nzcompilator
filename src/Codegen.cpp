#include "Codegen.hpp"
#include "Diagnostics.hpp"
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

// int is one type: i64 so values in the 32-bit range and up to signed 64-bit fit.
llvm::Type* Codegen::intTy()    { return llvm::Type::getInt64Ty(*context_); }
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
        case TypeKind::Bool:    return llvm::Type::getInt8Ty(*context_);   // 0 = false, 1 = true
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
        case TypeKind::Enum:
            return intTy();  // underlying integer (variant index)
        case TypeKind::TypeParam:
            return ptrTy();  // unresolved → ptr (should be substituted already)
        default:
            return ptrTy();
    }
}

void Codegen::declareRuntimeHelpers() {
    auto* i8p = i8PtrTy();
    auto* nzInt = intTy();                                    // NZ int = i64
    auto* i32 = llvm::Type::getInt32Ty(*context_);            // C ABI / indices still 32-bit
    auto* i64 = llvm::Type::getInt64Ty(*context_);
    auto* voidT = voidTy();

    // printf / malloc (fallback)
    auto* printfTy = llvm::FunctionType::get(i32, {i8p}, true);
    printfFn_ = llvm::Function::Create(printfTy, llvm::Function::ExternalLinkage, "printf", *module_);
    auto* mallocTy = llvm::FunctionType::get(i8p, {i64}, false);
    mallocFn_ = llvm::Function::Create(mallocTy, llvm::Function::ExternalLinkage, "nz_object_new", *module_);

    // nz runtime
    auto declare = [&](const char* name, llvm::FunctionType* ty) {
        return llvm::Function::Create(ty, llvm::Function::ExternalLinkage, name, *module_);
    };
    declare("nz_write", llvm::FunctionType::get(voidT, {i8p}, false));
    declare("nz_write_int", llvm::FunctionType::get(voidT, {nzInt}, false));
    declare("nz_array_to_string", llvm::FunctionType::get(i8p, {i8p, i8p}, false));
    declare("nz_write_str", llvm::FunctionType::get(voidT, {i8p}, false));
    declare("nz_read_line", llvm::FunctionType::get(i8p, {}, false));
    declare("nz_int_array_new", llvm::FunctionType::get(ptrTy(), {}, false));
    declare("nz_int_array_push", llvm::FunctionType::get(voidT, {ptrTy(), nzInt}, false));
    declare("nz_int_array_length", llvm::FunctionType::get(nzInt, {ptrTy()}, false));
    declare("nz_int_array_is_empty", llvm::FunctionType::get(boolTy(), {ptrTy()}, false));
    declare("nz_int_array_get", llvm::FunctionType::get(nzInt, {ptrTy(), nzInt}, false));
    declare("nz_int_array_set", llvm::FunctionType::get(voidT, {ptrTy(), nzInt, nzInt}, false));
    declare("nz_int_array_remove", llvm::FunctionType::get(voidT, {ptrTy(), nzInt}, false));
    declare("nz_int_array_remove_value", llvm::FunctionType::get(voidT, {ptrTy(), nzInt}, false));
    declare("nz_str_array_remove_value", llvm::FunctionType::get(voidT, {ptrTy(), ptrTy()}, false));
    declare("nz_str_array_get", llvm::FunctionType::get(i8p, {ptrTy(), nzInt}, false));
    declare("nz_str_concat", llvm::FunctionType::get(i8p, {i8p, i8p}, false));
    declare("nz_str_from_int", llvm::FunctionType::get(i8p, {nzInt}, false));
    declare("nz_str_from_double", llvm::FunctionType::get(i8p, {doubleTy()}, false));
    declare("nz_str_from_bool", llvm::FunctionType::get(i8p, {boolTy()}, false));
    declare("nz_str_dup", llvm::FunctionType::get(i8p, {i8p}, false));
    for (const char* n : {"nz_int_array_insert", "nz_wide_array_insert"})
        declare(n, llvm::FunctionType::get(voidT, {ptrTy(), nzInt, nzInt}, false));
    declare("nz_str_array_insert", llvm::FunctionType::get(voidT, {ptrTy(), nzInt, i8p}, false));
    for (const char* n : {"nz_int_array_reverse", "nz_str_array_reverse", "nz_int_array_sort",
                          "nz_double_array_sort", "nz_str_array_sort"})
        declare(n, llvm::FunctionType::get(voidT, {ptrTy()}, false));
    for (const char* n : {"nz_int_array_max", "nz_int_array_min", "nz_int_array_sum"})
        declare(n, llvm::FunctionType::get(nzInt, {ptrTy()}, false));
    for (const char* n : {"nz_double_array_max", "nz_double_array_min", "nz_double_array_sum"})
        declare(n, llvm::FunctionType::get(doubleTy(), {ptrTy()}, false));
    declare("nz_str_array_new", llvm::FunctionType::get(ptrTy(), {}, false));
    declare("nz_str_array_push", llvm::FunctionType::get(voidT, {ptrTy(), i8p}, false));
    declare("nz_str_array_remove", llvm::FunctionType::get(voidT, {ptrTy(), nzInt}, false));
    declare("nz_str_array_length", llvm::FunctionType::get(nzInt, {ptrTy()}, false));
    declare("nz_retain", llvm::FunctionType::get(voidT, {ptrTy()}, false));
    declare("nz_release", llvm::FunctionType::get(voidT, {ptrTy()}, false));
    {
        auto* i8 = llvm::Type::getInt8Ty(*context_);
        auto* p = ptrTy();
        auto fty = [&](llvm::Type* r, std::vector<llvm::Type*> a) { return llvm::FunctionType::get(r, a, false); };
        declare("nz_check_object", fty(voidT, {p}));
        declare("nz_str_from_bool8", fty(p, {i8}))->addParamAttr(0, llvm::Attribute::ZExt);
        declare("nz_str_or_null", fty(p, {p}));
        declare("nz_obj_to_string", fty(p, {p, i32}));
        declare("nz_wide_array_new", fty(p, {}));
        declare("nz_wide_array_push", fty(voidT, {p, i64}));
        declare("nz_wide_array_get", fty(i64, {p, i64}));
        declare("nz_wide_array_set", fty(voidT, {p, i64, i64}));
        declare("nz_wide_array_remove", fty(voidT, {p, i64}));
        declare("nz_wide_array_remove_value", fty(voidT, {p, i64}));
        declare("nz_thread_new", fty(p, {p, p}));
        declare("nz_thread_start", fty(voidT, {p}));
        declare("nz_thread_wait", fty(voidT, {p}));
        declare("nz_thread_is_alive", fty(boolTy(), {p}))->addRetAttr(llvm::Attribute::ZExt);
        declare("nz_thread_sleep", fty(voidT, {i32}));
        declare("nz_thread_pool_new", fty(p, {i32}));
        declare("nz_thread_pool_submit", fty(voidT, {p, p, p}));
        declare("nz_thread_pool_wait", fty(voidT, {p}));
        declare("nz_thread_pool_shutdown", fty(voidT, {p}));
        declare("nz_thread_pool_size", fty(i32, {p}));
        declare("nz_main_finish", fty(voidT, {}));
        declare("nz_future_new", fty(p, {}));
        declare("nz_future_run", fty(voidT, {p, p, p}));
        declare("nz_future_set", fty(voidT, {p, i64}));
        declare("nz_future_get", fty(i64, {p}));
        declare("nz_future_is_done", fty(boolTy(), {p}))->addRetAttr(llvm::Attribute::ZExt);
        declare("nz_exit", fty(voidT, {i32}));
        declare("nz_args_from_argv", fty(p, {i32, p}));  // (argc, argv) -> string[]
        declare("nz_set_args", fty(voidT, {i32, p}));     // (argc, argv): kept for System.args()
        declare("nz_args", fty(p, {}));                   // -> string[]
        declare("nz_user_name", fty(p, {}));
        declare("nz_platform_operating_system", fty(p, {}));
        declare("nz_platform_operating_system_version", fty(p, {}));
        declare("nz_platform_is_windows", fty(boolTy(), {}))->addRetAttr(llvm::Attribute::ZExt);
        declare("nz_platform_is_linux", fty(boolTy(), {}))->addRetAttr(llvm::Attribute::ZExt);
        declare("nz_platform_is_macos", fty(boolTy(), {}))->addRetAttr(llvm::Attribute::ZExt);
        declare("nz_lock_new", fty(p, {}));
        declare("nz_lock_lock", fty(voidT, {p}));
        declare("nz_lock_unlock", fty(voidT, {p}));
        declare("nz_now", fty(p, {}));
    }
    // exceptions
    declare("nz_try_push", llvm::FunctionType::get(ptrTy(), {}, false));
    declare("nz_str_array_set", llvm::FunctionType::get(voidT, {ptrTy(), nzInt, i8p}, false));
    declare("nz_str_equals", llvm::FunctionType::get(boolTy(), {i8p, i8p}, false));
    declare("nz_random_hex", llvm::FunctionType::get(i8p, {nzInt}, false));
    declare("nz_hmac_sha256_hex", llvm::FunctionType::get(i8p, {i8p, i8p}, false));
    declare("nz_pbkdf2_hex", llvm::FunctionType::get(i8p, {i8p, i8p, nzInt}, false));
    declare("nz_str_compare", llvm::FunctionType::get(nzInt, {i8p, i8p}, false));
    declare("nz_check_divisor", llvm::FunctionType::get(nzInt, {nzInt}, false));
    declare("nz_int_to_base", llvm::FunctionType::get(i8p, {nzInt, nzInt}, false));
    declare("nz_file_write", llvm::FunctionType::get(voidT, {i8p, i8p, i32}, false));
    declare("nz_file_write_bytes", llvm::FunctionType::get(voidT, {i8p, ptrTy(), i32}, false));
    declare("nz_file_read_bytes", llvm::FunctionType::get(ptrTy(), {i8p}, false));
    declare("nz_file_size", llvm::FunctionType::get(nzInt, {i8p}, false));
    declare("nz_byte_left", llvm::FunctionType::get(i8p, {i8p, nzInt}, false));
    declare("nz_byte_length", llvm::FunctionType::get(nzInt, {i8p}, false));
    declare("nz_char_code", llvm::FunctionType::get(nzInt, {i8p, nzInt}, false));
    declare("nz_from_char_code", llvm::FunctionType::get(i8p, {nzInt}, false));
    declare("nz_file_read", llvm::FunctionType::get(i8p, {i8p}, false));
    declare("nz_file_exists", llvm::FunctionType::get(boolTy(), {i8p}, false));
    declare("nz_hash_int", llvm::FunctionType::get(nzInt, {nzInt}, false));
    declare("nz_hash_double", llvm::FunctionType::get(nzInt, {doubleTy()}, false));
    declare("nz_hash_str", llvm::FunctionType::get(nzInt, {i8p}, false));
    declare("nz_hash_ptr", llvm::FunctionType::get(nzInt, {i8p}, false));
    declare("nz_try_end", llvm::FunctionType::get(voidT, {}, false));
    declare("nz_throw", llvm::FunctionType::get(voidT, {i8p}, false));
    declare("nz_caught_message", llvm::FunctionType::get(i8p, {}, false));
    declare("nz_caught_kind", llvm::FunctionType::get(i8p, {}, false));
    declare("nz_throw_kind", llvm::FunctionType::get(voidT, {i8p, i8p}, false));
    declare("nz_exception_matches", llvm::FunctionType::get(boolTy(), {i8p, i8p}, false))
        ->addRetAttr(llvm::Attribute::ZExt);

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
    declare("nz_http_connect", llvm::FunctionType::get(i32, {i8p, i32, i32}, false));
    declare("nz_http_recv_all", llvm::FunctionType::get(i8p, {i32, i32}, false));
    declare("nz_http_dechunk", llvm::FunctionType::get(i8p, {i8p}, false));

    // random (LCG)
    declare("nz_rand_seed", llvm::FunctionType::get(voidT, {i32}, false));
    declare("nz_rand", llvm::FunctionType::get(i32, {}, false));
    declare("nz_rand_double", llvm::FunctionType::get(doubleTy(), {}, false));
    declare("nz_rand_range", llvm::FunctionType::get(nzInt, {nzInt, nzInt}, false));
    // string methods
    declare("nz_str_length", llvm::FunctionType::get(nzInt, {i8p}, false));
    declare("nz_str_trim", llvm::FunctionType::get(i8p, {i8p}, false));
    declare("nz_str_is_empty", llvm::FunctionType::get(boolTy(), {i8p}, false));
    declare("nz_str_starts_with", llvm::FunctionType::get(boolTy(), {i8p, i8p}, false));
    declare("nz_str_ends_with", llvm::FunctionType::get(boolTy(), {i8p, i8p}, false));
    declare("nz_str_substring", llvm::FunctionType::get(i8p, {i8p, nzInt}, false));
    declare("nz_str_substring2", llvm::FunctionType::get(i8p, {i8p, nzInt, nzInt}, false));
    declare("nz_str_index_of", llvm::FunctionType::get(i32, {i8p, i8p}, false));
    declare("nz_str_index_of_from", llvm::FunctionType::get(i32, {i8p, i8p, nzInt}, false));
    declare("nz_str_last_index_of", llvm::FunctionType::get(i32, {i8p, i8p}, false));
    declare("nz_str_to_lower", llvm::FunctionType::get(i8p, {i8p}, false));
    declare("nz_str_to_upper", llvm::FunctionType::get(i8p, {i8p}, false));
    declare("nz_str_contains", llvm::FunctionType::get(boolTy(), {i8p, i8p}, false));
    declare("nz_str_replace", llvm::FunctionType::get(i8p, {i8p, i8p, i8p}, false));
    declare("nz_str_replace_all", llvm::FunctionType::get(i8p, {i8p, i8p, i8p}, false));
    declare("nz_str_split", llvm::FunctionType::get(ptrTy(), {i8p, i8p}, false));
    declare("nz_str_pad_left", llvm::FunctionType::get(i8p, {i8p, nzInt, i8p}, false));
    declare("nz_str_pad_right", llvm::FunctionType::get(i8p, {i8p, nzInt, i8p}, false));
    declare("nz_str_left", llvm::FunctionType::get(i8p, {i8p, nzInt}, false));
    declare("nz_str_right", llvm::FunctionType::get(i8p, {i8p, nzInt}, false));
    declare("nz_str_reverse", llvm::FunctionType::get(i8p, {i8p}, false));
    declare("nz_str_to_char", llvm::FunctionType::get(ptrTy(), {i8p}, false));
    declare("nz_str_repeat", llvm::FunctionType::get(i8p, {i8p, nzInt}, false));
    declare("nz_str_join", llvm::FunctionType::get(i8p, {ptrTy(), i8p}, false));
    for (const char* n : {"nz_str_equals", "nz_str_is_empty", "nz_file_exists", "nz_str_starts_with",
                          "nz_str_ends_with", "nz_int_array_is_empty", "nz_str_contains",
                          "nz_path_is_absolute", "nz_path_is_file", "nz_path_is_dir",
                          "nz_path_mkdir", "nz_path_remove", "nz_path_copy", "nz_path_rename",
                          "nz_proc_is_running", "nz_proc_kill", "nz_proc_set_env"})
        module_->getFunction(n)->addRetAttr(llvm::Attribute::ZExt);
    module_->getFunction("nz_str_from_bool")->addParamAttr(0, llvm::Attribute::ZExt);
    // parse / format
    declare("nz_parse_int", llvm::FunctionType::get(nzInt, {i8p}, false));
    declare("nz_parse_int_base", llvm::FunctionType::get(nzInt, {i8p, nzInt}, false));
    declare("nz_str_char_at", llvm::FunctionType::get(i8p, {i8p, intTy()}, false));
    declare("nz_parse_double", llvm::FunctionType::get(doubleTy(), {i8p}, false));
    declare("nz_parse_bool", llvm::FunctionType::get(boolTy(), {i8p}, false))->addRetAttr(llvm::Attribute::ZExt);
    declare("nz_double_to_int", llvm::FunctionType::get(nzInt, {doubleTy()}, false));
    declare("nz_to_binary_string", llvm::FunctionType::get(i8p, {nzInt}, false));
    declare("nz_to_hex_string", llvm::FunctionType::get(i8p, {nzInt}, false));
    declare("nz_to_octal_string", llvm::FunctionType::get(i8p, {nzInt}, false));
}

llvm::Value* Codegen::getOrCreateString(const std::string& s) {
    return builder_->CreateGlobalStringPtr(s);
}

llvm::AllocaInst* Codegen::createEntryBlockAlloca(llvm::Function* fn, llvm::Type* ty, const std::string& name) {
    llvm::IRBuilder<> tmp(&fn->getEntryBlock(), fn->getEntryBlock().begin());
    return tmp.CreateAlloca(ty, nullptr, name);
}

//static bool isBoolTy(llvm::Type* t) { return t->isIntegerTy(1) || t->isIntegerTy(8); }

llvm::Value* Codegen::rt(const char* name, std::vector<llvm::Value*> args) {
    return callRuntime(module_->getFunction(name), std::move(args));
}

// NZ int is i64 while parts of the C runtime take/return int32_t. All runtime calls go through
// here: int arguments are converted to the parameter width, int32 results are sign-extended back.
llvm::Value* Codegen::callRuntime(llvm::Function* fn, std::vector<llvm::Value*> args, const char* name) {
    llvm::FunctionType* ft = fn->getFunctionType();
    for (size_t i = 0; i < args.size() && i < ft->getNumParams(); ++i) {
        llvm::Type* want = ft->getParamType(i);
        llvm::Type* have = args[i] ? args[i]->getType() : nullptr;
        if (!have || have == want || !have->isIntegerTy() || !want->isIntegerTy()) continue;
        args[i] = have->getIntegerBitWidth() <= 8 ? builder_->CreateZExt(args[i], want)
                                                  : builder_->CreateSExtOrTrunc(args[i], want);
    }
    llvm::Value* r = builder_->CreateCall(fn, args, ft->getReturnType()->isVoidTy() ? "" : name);
    if (r->getType()->isIntegerTy(32)) r = builder_->CreateSExt(r, intTy());
    return r;
}

// Zero value of a type: 0, 0.0, false (0) or a null pointer. int, double and bool have no "null" value.
llvm::Constant* Codegen::zeroOf(llvm::Type* t) {
    return llvm::Constant::getNullValue(t);
}

// Default value of a declared type: 0, 0.0, false, "" for string, null for arrays and objects.
llvm::Constant* Codegen::defaultOf(const Type& type, llvm::Type* t) {
    if (type.kind == TypeKind::String && t->isPointerTy()) {
        auto* gv = module_->getGlobalVariable("nz.str.empty", true);
        if (!gv) {
            auto* init = llvm::ConstantDataArray::getString(*context_, "", true);
            gv = new llvm::GlobalVariable(*module_, init->getType(), true, llvm::GlobalValue::PrivateLinkage, init, "nz.str.empty");
        }
        return gv;
    }
    return zeroOf(t);
}

llvm::Value* Codegen::requireObject(llvm::Value* obj) {
    if (obj && obj->getType()->isPointerTy()) rt("nz_check_object", {obj});
    return obj;
}

llvm::Value* Codegen::codegenError(const Token& at, const std::string& msg) {
    std::cerr << Diagnostics::format(at, "error", msg) << "\n";
    failed_ = true;
    Diagnostics::errorReported();
    return nullptr;
}

llvm::Value* Codegen::toConditionI1(llvm::Value* val) {
    if (!val) return nullptr;
    llvm::Type* ty = val->getType();
    if (ty->isIntegerTy(1)) return val;
    if (ty->isIntegerTy()) return builder_->CreateICmpNE(val, llvm::ConstantInt::get(ty, 0), "tobool");
    if (ty->isFloatingPointTy()) return builder_->CreateFCmpONE(val, llvm::ConstantFP::get(ty, 0.0), "tobool");
    if (ty->isPointerTy()) return builder_->CreateIsNotNull(val, "tobool");
    return nullptr;
}

llvm::Value* Codegen::coerceValue(llvm::Value* val, llvm::Type* targetTy) {
    if (!val || !targetTy) return val;
    llvm::Type* srcTy = val->getType();
    if (srcTy == targetTy) return val;
    if (targetTy->isVoidTy()) return nullptr;

    // (the semantic analyzer rejects `null` for int / double / bool; this is only a safe fallback)
    if (llvm::isa<llvm::ConstantPointerNull>(val) && !targetTy->isPointerTy()) return zeroOf(targetTy);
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

    if (srcTy->isIntegerTy() && targetTy->isIntegerTy()) return srcTy->getIntegerBitWidth() <= 8 ? builder_->CreateZExtOrTrunc(val, targetTy)
                                               : builder_->CreateSExtOrTrunc(val, targetTy);
    if (srcTy->isIntegerTy()) return builder_->CreateSIToFP(val, targetTy);
    return builder_->CreateFPToSI(val, targetTy);
}

// ------------------------------------------------------------
// Generic monomorphization
// ------------------------------------------------------------


// Element kind helpers (shared)
int Codegen::elemKindOf(const Type& e) {
    if (e.kind == TypeKind::String) return 1;
    // Enums are i64 values pushed with nz_int_array_add, so they must be read and written the same way.
    if (e.kind == TypeKind::Int || e.kind == TypeKind::Bool || e.kind == TypeKind::Enum ||
        e.kind == TypeKind::Unknown) return 0;
    return 2;
}

int Codegen::arrayElemIsString(const Type& t) {
    if (t.kind != TypeKind::Array || !t.element) return -1;
    return t.element->kind == TypeKind::String ? 1 : 0;
}

// ---- emit ---------------------------------------------------------------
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
