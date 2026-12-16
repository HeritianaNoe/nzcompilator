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
    declare("nz_int_array_remove_value", llvm::FunctionType::get(voidT, {ptrTy(), i32}, false));
    declare("nz_str_array_remove_value", llvm::FunctionType::get(voidT, {ptrTy(), ptrTy()}, false));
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
        declare("nz_wide_array_remove_value", fty(voidT, {p, i64}));
        declare("nz_wide_array_pop", fty(i64, {p}));
        declare("nz_thread_new", fty(p, {p, p}));
        declare("nz_thread_start", fty(voidT, {p}));
        declare("nz_thread_wait", fty(voidT, {p}));
        declare("nz_thread_is_alive", fty(boolTy(), {p}))->addRetAttr(llvm::Attribute::ZExt);
        declare("nz_thread_sleep", fty(voidT, {i32}));
        declare("nz_threads_wait_all", fty(voidT, {}));
        declare("nz_future_new", fty(p, {}));
        declare("nz_future_run", fty(voidT, {p, p, p}));
        declare("nz_future_set", fty(voidT, {p, i64}));
        declare("nz_future_get", fty(i64, {p}));
        declare("nz_future_is_done", fty(boolTy(), {p}))->addRetAttr(llvm::Attribute::ZExt);
        declare("nz_exit", fty(voidT, {i32}));
        declare("nz_args_from_argv", fty(p, {i32, p}));  // (argc, argv) -> string[]
        declare("nz_set_args", fty(voidT, {i32, p}));     // (argc, argv): kept for System.args()
        declare("nz_args", fty(p, {}));                   // -> string[]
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
    declare("nz_http_connect", llvm::FunctionType::get(i32, {i8p, i32, i32}, false));
    declare("nz_http_recv_all", llvm::FunctionType::get(i8p, {i32, i32}, false));
    declare("nz_http_dechunk", llvm::FunctionType::get(i8p, {i8p}, false));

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
                          "nz_str_ends_with", "nz_int_array_is_empty", "nz_str_contains",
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

//static bool isBoolTy(llvm::Type* t) { return t->isIntegerTy(1) || t->isIntegerTy(8); }

static constexpr uint64_t kNullDoubleBits = 0x7FF8000000004E5AULL;   // reserved NaN payload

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


// Element kind helpers (shared)
int Codegen::elemKindOf(const Type& e) {
    if (e.kind == TypeKind::String) return 1;
    if (e.kind == TypeKind::Int || e.kind == TypeKind::Bool || e.kind == TypeKind::Unknown) return 0;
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
