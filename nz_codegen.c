#define _POSIX_C_SOURCE 200809L
#include "nz_codegen.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <llvm-c/BitWriter.h>
#include <llvm-c/Analysis.h>

typedef struct CgVar {
    char *name;
    LLVMValueRef alloca_ptr;
    LLVMTypeRef llvm_ty;
    NzType *nz_ty;
    struct CgVar *next;
} CgVar;

typedef struct {
    NzClassDecl *cls;
    LLVMTypeRef struct_ty;
    LLVMTypeRef vtable_ty;
    LLVMValueRef vtable_global;
    char **vtable_method_names;
    size_t vtable_method_count;
} CgClassInfo;

static CgClassInfo *g_classes = NULL;
static size_t g_class_count = 0;
static CgVar *g_vars = NULL;
static LLVMValueRef g_this_val = NULL;
static NzClassDecl *g_this_cls = NULL;
static LLVMBasicBlockRef g_break_block = NULL;

static CgClassInfo *get_class_info(const char *name) {
    for (size_t i = 0; i < g_class_count; i++) {
        if (strcmp(g_classes[i].cls->name, name) == 0) return &g_classes[i];
    }
    return NULL;
}

static NzClassDecl *find_cls_ast(NzProgram *prog, const char *name) {
    for (size_t i = 0; i < prog->decl_count; i++) {
        if (prog->decls[i]->kind == DECL_CLASS && strcmp(prog->decls[i]->as.cls.name, name) == 0) {
            return &prog->decls[i]->as.cls;
        }
    }
    return NULL;
}

static NzStructDecl *find_strct_ast(NzProgram *prog, const char *name) {
    for (size_t i = 0; i < prog->decl_count; i++) {
        if (prog->decls[i]->kind == DECL_STRUCT && strcmp(prog->decls[i]->as.strct.name, name) == 0) {
            return &prog->decls[i]->as.strct;
        }
    }
    return NULL;
}

static LLVMTypeRef nz_to_llvm_type(NzCodegen *cg, NzType *t) {
    if (!t) return LLVMInt64TypeInContext(cg->ctx);
    switch (t->kind) {
        case TY_VOID:   return LLVMVoidTypeInContext(cg->ctx);
        case TY_INT:    return LLVMInt64TypeInContext(cg->ctx);
        case TY_BOOL:   return LLVMInt1TypeInContext(cg->ctx);
        case TY_DOUBLE: return LLVMDoubleTypeInContext(cg->ctx);
        case TY_STRING: return LLVMPointerType(LLVMInt8TypeInContext(cg->ctx), 0);
        case TY_ARRAY:
        case TY_STRUCT:
        case TY_CLASS:
        case TY_INTERFACE:
        case TY_NULL:
        default:        return LLVMPointerType(LLVMInt8TypeInContext(cg->ctx), 0);
    }
}

static CgVar *cg_find_var(const char *name) {
    for (CgVar *v = g_vars; v; v = v->next) {
        if (strcmp(v->name, name) == 0) return v;
    }
    return NULL;
}

static void cg_push_var(const char *name, LLVMValueRef alloca_ptr, LLVMTypeRef llvm_ty, NzType *nz_ty) {
    CgVar *v = (CgVar *)malloc(sizeof(CgVar));
    v->name = strdup(name);
    v->alloca_ptr = alloca_ptr;
    v->llvm_ty = llvm_ty;
    v->nz_ty = nz_ty;
    v->next = g_vars;
    g_vars = v;
}

static void cg_pop_vars_to(CgVar *mark) {
    while (g_vars != mark) {
        CgVar *t = g_vars;
        g_vars = t->next;
        free(t->name);
        free(t);
    }
}

static LLVMValueRef get_or_declare_rt(NzCodegen *cg, const char *name, LLVMTypeRef ret_ty,
                                     LLVMTypeRef *param_tys, unsigned param_count, bool vararg) {
    LLVMValueRef fn = LLVMGetNamedFunction(cg->module, name);
    if (fn) return fn;
    LLVMTypeRef ft = LLVMFunctionType(ret_ty, param_tys, param_count, vararg);
    return LLVMAddFunction(cg->module, name, ft);
}

static LLVMValueRef build_string_literal(NzCodegen *cg, const char *raw) {
    /* Supports simple {expr} interpolation by building concatenation calls */
    size_t len = strlen(raw);
    bool has_interp = (strchr(raw, '{') != NULL);
    if (!has_interp) {
        return LLVMBuildGlobalStringPtr(cg->builder, raw, "str");
    }

    LLVMTypeRef i8ptr = LLVMPointerType(LLVMInt8TypeInContext(cg->ctx), 0);
    LLVMValueRef concat_fn = get_or_declare_rt(cg, "nz_str_concat", i8ptr, (LLVMTypeRef[]){i8ptr, i8ptr}, 2, false);
    LLVMValueRef i64_to_str = get_or_declare_rt(cg, "nz_int_to_str", i8ptr, (LLVMTypeRef[]){LLVMInt64TypeInContext(cg->ctx)}, 1, false);
    LLVMValueRef dbl_to_str = get_or_declare_rt(cg, "nz_double_to_str", i8ptr, (LLVMTypeRef[]){LLVMDoubleTypeInContext(cg->ctx)}, 1, false);

    LLVMValueRef acc = LLVMBuildGlobalStringPtr(cg->builder, "", "empty_str");
    size_t i = 0;
    while (i < len) {
        if (raw[i] == '{') {
            size_t end = i + 1;
            while (end < len && raw[end] != '}') end++;
            size_t expr_len = end - (i + 1);
            char *sub = (char *)malloc(expr_len + 1);
            memcpy(sub, raw + i + 1, expr_len);
            sub[expr_len] = '\0';

            /* Evaluate identifier or simple expression */
            LLVMValueRef part_str = NULL;
            CgVar *v = cg_find_var(sub);
            if (v) {
                LLVMValueRef val = LLVMBuildLoad2(cg->builder, v->llvm_ty, v->alloca_ptr, sub);
                if (v->nz_ty && v->nz_ty->kind == TY_INT) {
                    part_str = LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(i64_to_str), i64_to_str, &val, 1, "itostr");
                } else if (v->nz_ty && v->nz_ty->kind == TY_DOUBLE) {
                    part_str = LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(dbl_to_str), dbl_to_str, &val, 1, "dtostr");
                } else {
                    part_str = LLVMBuildBitCast(cg->builder, val, i8ptr, "sval");
                }
            } else {
                part_str = LLVMBuildGlobalStringPtr(cg->builder, sub, "interp_raw");
            }
            free(sub);
            acc = LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(concat_fn), concat_fn,
                                 (LLVMValueRef[]){acc, part_str}, 2, "scat");
            i = (end < len) ? end + 1 : len;
        } else {
            size_t start = i;
            while (i < len && raw[i] != '{') i++;
            size_t seg_len = i - start;
            char *seg = (char *)malloc(seg_len + 1);
            memcpy(seg, raw + start, seg_len);
            seg[seg_len] = '\0';
            LLVMValueRef lit = LLVMBuildGlobalStringPtr(cg->builder, seg, "sseg");
            free(seg);
            acc = LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(concat_fn), concat_fn,
                                 (LLVMValueRef[]){acc, lit}, 2, "scat");
        }
    }
    return acc;
}

static int get_class_field_index(NzClassDecl *cls, const char *field_name) {
    /* Slot 0 is vtable pointer */
    int idx = 1;
    if (cls->super_name) {
        NzClassDecl *sup = find_cls_ast(NULL, cls->super_name);
        (void)sup;
    }
    for (size_t i = 0; i < cls->field_count; i++) {
        if (strcmp(cls->fields[i].name, field_name) == 0) return idx + (int)i;
    }
    return -1;
}

static LLVMValueRef gen_expr(NzCodegen *cg, NzExpr *e);
static void gen_stmt(NzCodegen *cg, NzStmt *st);

static LLVMValueRef gen_lvalue_ptr(NzCodegen *cg, NzExpr *tgt) {
    LLVMTypeRef i8ptr = LLVMPointerType(LLVMInt8TypeInContext(cg->ctx), 0);
    if (tgt->kind == EXPR_IDENT) {
        CgVar *v = cg_find_var(tgt->as.ident);
        if (v) return v->alloca_ptr;
        if (g_this_val && g_this_cls) {
            int fidx = get_class_field_index(g_this_cls, tgt->as.ident);
            CgClassInfo *ci = get_class_info(g_this_cls->name);
            if (fidx >= 0 && ci) {
                LLVMValueRef cast_this = LLVMBuildBitCast(cg->builder, g_this_val,
                                                          LLVMPointerType(ci->struct_ty, 0), "this_c");
                return LLVMBuildStructGEP2(cg->builder, ci->struct_ty, cast_this, (unsigned)fidx, "fld_ptr");
            }
        }
    } else if (tgt->kind == EXPR_MEMBER) {
        LLVMValueRef obj = gen_expr(cg, tgt->as.member.target);
        NzType *ot = tgt->as.member.target->inferred_type;
        if (ot && ot->kind == TY_CLASS && ot->name) {
            /* Check setter method `set<Name>` first */
            char setter_name[128];
            snprintf(setter_name, sizeof(setter_name), "set%s", tgt->as.member.member);
            CgClassInfo *ci = get_class_info(ot->name);
            if (ci) {
                int fidx = get_class_field_index(ci->cls, tgt->as.member.member);
                if (fidx >= 0) {
                    LLVMValueRef cptr = LLVMBuildBitCast(cg->builder, obj, LLVMPointerType(ci->struct_ty, 0), "optr");
                    return LLVMBuildStructGEP2(cg->builder, ci->struct_ty, cptr, (unsigned)fidx, "m_fld");
                }
            }
        }
        if (ot && ot->kind == TY_STRUCT && ot->name) {
            NzStructDecl *sd = find_strct_ast(cg->prog, ot->name);
            if (sd) {
                for (size_t i = 0; i < sd->field_count; i++) {
                    if (strcmp(sd->fields[i].name, tgt->as.member.member) == 0) {
                        LLVMTypeRef fty = nz_to_llvm_type(cg, sd->fields[i].type);
                        LLVMTypeRef st_ty = LLVMStructTypeInContext(cg->ctx, &fty, 1, false);
                        (void)st_ty;
                        LLVMValueRef get_fn = get_or_declare_rt(cg, "nz_map_get_ptr",
                                                               LLVMPointerType(i8ptr, 0),
                                                               (LLVMTypeRef[]){i8ptr, i8ptr}, 2, false);
                        LLVMValueRef kstr = LLVMBuildGlobalStringPtr(cg->builder, tgt->as.member.member, "sfk");
                        return LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(get_fn), get_fn,
                                              (LLVMValueRef[]){obj, kstr}, 2, "sfptr");
                    }
                }
            }
        }
    } else if (tgt->kind == EXPR_INDEX) {
        LLVMValueRef arr = gen_expr(cg, tgt->as.index.target);
        LLVMValueRef idx = gen_expr(cg, tgt->as.index.index);
        NzType *tt = tgt->as.index.target->inferred_type;
        if (tt && tt->kind == TY_STRUCT) {
            LLVMValueRef k = (tgt->as.index.index->kind == EXPR_STRING)
                                 ? LLVMBuildGlobalStringPtr(cg->builder, tgt->as.index.index->as.str_val, "mk")
                                 : idx;
            LLVMValueRef fn = get_or_declare_rt(cg, "nz_map_get_ptr", LLVMPointerType(i8ptr, 0),
                                                (LLVMTypeRef[]){i8ptr, i8ptr}, 2, false);
            return LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(fn), fn, (LLVMValueRef[]){arr, k}, 2, "mptr");
        }
        LLVMValueRef idx64 = LLVMBuildZExtOrTrunc(cg->builder, idx, LLVMInt64TypeInContext(cg->ctx), "i64");
        LLVMValueRef fn = get_or_declare_rt(cg, "nz_arr_at_ptr", LLVMPointerType(i8ptr, 0),
                                            (LLVMTypeRef[]){i8ptr, LLVMInt64TypeInContext(cg->ctx)}, 2, false);
        return LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(fn), fn, (LLVMValueRef[]){arr, idx64}, 2, "aptr");
    }
    return NULL;
}

static LLVMValueRef gen_expr(NzCodegen *cg, NzExpr *e) {
    LLVMTypeRef i8ptr = LLVMPointerType(LLVMInt8TypeInContext(cg->ctx), 0);
    LLVMTypeRef i64 = LLVMInt64TypeInContext(cg->ctx);
    LLVMTypeRef i1 = LLVMInt1TypeInContext(cg->ctx);
    LLVMTypeRef f64 = LLVMDoubleTypeInContext(cg->ctx);

    switch (e->kind) {
        case EXPR_INT:
            return LLVMConstInt(i64, (unsigned long long)e->as.int_val, true);
        case EXPR_FLOAT:
            return LLVMConstReal(f64, e->as.float_val);
        case EXPR_BOOL:
            return LLVMConstInt(i1, e->as.bool_val ? 1 : 0, false);
        case EXPR_STRING:
            return build_string_literal(cg, e->as.str_val);
        case EXPR_NULL:
            return LLVMConstPointerNull(i8ptr);
        case EXPR_THIS:
            return g_this_val ? g_this_val : LLVMConstPointerNull(i8ptr);
        case EXPR_IDENT: {
            CgVar *v = cg_find_var(e->as.ident);
            if (v) {
                LLVMValueRef chk = get_or_declare_rt(cg, "nz_guard_non_null", LLVMVoidTypeInContext(cg->ctx),
                                                     (LLVMTypeRef[]){i8ptr}, 1, false);
                if (v->nz_ty && (v->nz_ty->kind == TY_CLASS || v->nz_ty->kind == TY_ARRAY || v->nz_ty->kind == TY_STRUCT)) {
                    LLVMValueRef ld = LLVMBuildLoad2(cg->builder, v->llvm_ty, v->alloca_ptr, e->as.ident);
                    LLVMValueRef castp = LLVMBuildBitCast(cg->builder, ld, i8ptr, "chk_p");
                    LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(chk), chk, &castp, 1, "");
                    return ld;
                }
                return LLVMBuildLoad2(cg->builder, v->llvm_ty, v->alloca_ptr, e->as.ident);
            }
            if (g_this_val && g_this_cls) {
                int fidx = get_class_field_index(g_this_cls, e->as.ident);
                CgClassInfo *ci = get_class_info(g_this_cls->name);
                if (fidx >= 0 && ci) {
                    LLVMValueRef cptr = LLVMBuildBitCast(cg->builder, g_this_val, LLVMPointerType(ci->struct_ty, 0), "tc");
                    LLVMValueRef fptr = LLVMBuildStructGEP2(cg->builder, ci->struct_ty, cptr, (unsigned)fidx, "fp");
                    return LLVMBuildLoad2(cg->builder, LLVMStructGetTypeAtIndex(ci->struct_ty, (unsigned)fidx), fptr, e->as.ident);
                }
            }
            return LLVMConstInt(i64, 0, false);
        }
        case EXPR_UNARY: {
            NzTokenKind op = e->as.unary.op;
            if (op == TOK_INC || op == TOK_DEC) {
                LLVMValueRef ptr = gen_lvalue_ptr(cg, e->as.unary.operand);
                if (ptr) {
                    LLVMValueRef cur = LLVMBuildLoad2(cg->builder, i64, ptr, "inc_cur");
                    LLVMValueRef delta = LLVMConstInt(i64, (op == TOK_INC) ? 1 : -1, true);
                    LLVMValueRef nxt = LLVMBuildAdd(cg->builder, cur, delta, "inc_nxt");
                    LLVMBuildStore(cg->builder, nxt, ptr);
                    return e->as.unary.postfix ? cur : nxt;
                }
            }
            LLVMValueRef v = gen_expr(cg, e->as.unary.operand);
            if (op == TOK_BANG) return LLVMBuildNot(cg->builder, v, "not");
            if (op == TOK_TILDE) return LLVMBuildNot(cg->builder, v, "bnot");
            if (op == TOK_MINUS) {
                if (LLVMTypeOf(v) == f64) return LLVMBuildFNeg(cg->builder, v, "fneg");
                return LLVMBuildNeg(cg->builder, v, "neg");
            }
            return v;
        }
        case EXPR_BINARY: {
            LLVMValueRef l = gen_expr(cg, e->as.binary.left);
            LLVMValueRef r = gen_expr(cg, e->as.binary.right);
            NzTokenKind op = e->as.binary.op;

            if (op == TOK_PLUS && e->inferred_type && e->inferred_type->kind == TY_STRING) {
                LLVMValueRef cfn = get_or_declare_rt(cg, "nz_str_concat", i8ptr, (LLVMTypeRef[]){i8ptr, i8ptr}, 2, false);
                return LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(cfn), cfn, (LLVMValueRef[]){l, r}, 2, "sadd");
            }

            bool is_fp = (LLVMTypeOf(l) == f64 || LLVMTypeOf(r) == f64);
            if (is_fp) {
                if (LLVMTypeOf(l) != f64) l = LLVMBuildSIToFP(cg->builder, l, f64, "l2f");
                if (LLVMTypeOf(r) != f64) r = LLVMBuildSIToFP(cg->builder, r, f64, "r2f");
                switch (op) {
                    case TOK_PLUS:  return LLVMBuildFAdd(cg->builder, l, r, "fadd");
                    case TOK_MINUS: return LLVMBuildFSub(cg->builder, l, r, "fsub");
                    case TOK_STAR:  return LLVMBuildFMul(cg->builder, l, r, "fmul");
                    case TOK_SLASH: return LLVMBuildFDiv(cg->builder, l, r, "fdiv");
                    case TOK_LT:    return LLVMBuildFCmp(cg->builder, LLVMRealOLT, l, r, "flt");
                    case TOK_LTE:   return LLVMBuildFCmp(cg->builder, LLVMRealOLE, l, r, "fle");
                    case TOK_GT:    return LLVMBuildFCmp(cg->builder, LLVMRealOGT, l, r, "fgt");
                    case TOK_GTE:   return LLVMBuildFCmp(cg->builder, LLVMRealOGE, l, r, "fge");
                    case TOK_EQEQ:  return LLVMBuildFCmp(cg->builder, LLVMRealOEQ, l, r, "feq");
                    case TOK_NEQ:   return LLVMBuildFCmp(cg->builder, LLVMRealONE, l, r, "fne");
                    default: break;
                }
            }

            switch (op) {
                case TOK_PLUS:  return LLVMBuildAdd(cg->builder, l, r, "add");
                case TOK_MINUS: return LLVMBuildSub(cg->builder, l, r, "sub");
                case TOK_STAR:  return LLVMBuildMul(cg->builder, l, r, "mul");
                case TOK_SLASH: return LLVMBuildSDiv(cg->builder, l, r, "div");
                case TOK_PIPE:  return LLVMBuildOr(cg->builder, l, r, "bor");
                case TOK_AMP:   return LLVMBuildAnd(cg->builder, l, r, "band");
                case TOK_CARET: return LLVMBuildXor(cg->builder, l, r, "bxor");
                case TOK_SHL:   return LLVMBuildShl(cg->builder, l, r, "shl");
                case TOK_SHR:   return LLVMBuildAShr(cg->builder, l, r, "shr");
                case TOK_AND:   return LLVMBuildAnd(cg->builder, l, r, "and");
                case TOK_OR:    return LLVMBuildOr(cg->builder, l, r, "or");
                case TOK_LT:    return LLVMBuildICmp(cg->builder, LLVMIntSLT, l, r, "lt");
                case TOK_LTE:   return LLVMBuildICmp(cg->builder, LLVMIntSLE, l, r, "le");
                case TOK_GT:    return LLVMBuildICmp(cg->builder, LLVMIntSGT, l, r, "gt");
                case TOK_GTE:   return LLVMBuildICmp(cg->builder, LLVMIntSGE, l, r, "ge");
                case TOK_EQEQ:  return LLVMBuildICmp(cg->builder, LLVMIntEQ, l, r, "eq");
                case TOK_NEQ:   return LLVMBuildICmp(cg->builder, LLVMIntNE, l, r, "ne");
                default: break;
            }
            return LLVMConstInt(i64, 0, false);
        }
        case EXPR_TERNARY: {
            LLVMValueRef c = gen_expr(cg, e->as.ternary.cond);
            if (LLVMTypeOf(c) != i1) {
                c = LLVMBuildICmp(cg->builder, LLVMIntNE, c, LLVMConstInt(LLVMTypeOf(c), 0, false), "tcond");
            }
            LLVMValueRef t = gen_expr(cg, e->as.ternary.then_expr);
            LLVMValueRef f = gen_expr(cg, e->as.ternary.else_expr);
            return LLVMBuildSelect(cg->builder, c, t, f, "tsel");
        }
        case EXPR_ASSIGN: {
            NzExpr *tgt = e->as.assign.target;
            /* Support setter property style: x.setNom = "Tiana" */
            if (tgt->kind == EXPR_MEMBER && tgt->as.member.target->inferred_type &&
                tgt->as.member.target->inferred_type->kind == TY_CLASS) {
                const char *cname = tgt->as.member.target->inferred_type->name;
                NzClassDecl *cd = find_cls_ast(cg->prog, cname);
                if (cd) {
                    for (size_t i = 0; i < cd->method_count; i++) {
                        if (strcmp(cd->methods[i].name, tgt->as.member.member) == 0 && cd->methods[i].is_setter) {
                            LLVMValueRef obj = gen_expr(cg, tgt->as.member.target);
                            LLVMValueRef val = gen_expr(cg, e->as.assign.value);
                            char sym_name[256];
                            snprintf(sym_name, sizeof(sym_name), "nz_%s_%s", cname, cd->methods[i].name);
                            LLVMValueRef sfn = LLVMGetNamedFunction(cg->module, sym_name);
                            if (sfn) {
                                LLVMValueRef pty = LLVMTypeOf(val);
                                LLVMValueRef ft = LLVMFunctionType(nz_to_llvm_type(cg, cd->methods[i].ret_type),
                                                                   (LLVMTypeRef[]){i8ptr, pty}, 2, false);
                                LLVMBuildCall2(cg->builder, ft, sfn, (LLVMValueRef[]){obj, val}, 2, "");
                                return val;
                            }
                        }
                    }
                }
            }

            LLVMValueRef val = gen_expr(cg, e->as.assign.value);
            LLVMValueRef slot = gen_lvalue_ptr(cg, tgt);
            if (!slot) return val;

            LLVMTypeRef slot_elem_ty = i64;
            if (tgt->kind == EXPR_IDENT) {
                CgVar *v = cg_find_var(tgt->as.ident);
                if (v) slot_elem_ty = v->llvm_ty;
            } else if (tgt->kind == EXPR_INDEX || (tgt->kind == EXPR_MEMBER && tgt->as.member.target->inferred_type &&
                       tgt->as.member.target->inferred_type->kind == TY_STRUCT)) {
                /* slot is i8** storing boxed/cast value */
                LLVMValueRef cast_v = val;
                if (LLVMTypeOf(val) == i64) {
                    LLVMValueRef box_fn = get_or_declare_rt(cg, "nz_box_int", i8ptr, (LLVMTypeRef[]){i64}, 1, false);
                    cast_v = LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(box_fn), box_fn, &val, 1, "box_i");
                } else if (LLVMTypeOf(val) != i8ptr) {
                    cast_v = LLVMBuildBitCast(cg->builder, val, i8ptr, "cast_i8p");
                }
                LLVMBuildStore(cg->builder, cast_v, slot);
                return val;
            }

            if (e->as.assign.op != TOK_EQ) {
                LLVMValueRef cur = LLVMBuildLoad2(cg->builder, slot_elem_ty, slot, "cur_v");
                if (e->as.assign.op == TOK_PLUS_EQ) val = LLVMBuildAdd(cg->builder, cur, val, "peq");
                else if (e->as.assign.op == TOK_MINUS_EQ) val = LLVMBuildSub(cg->builder, cur, val, "meq");
                else if (e->as.assign.op == TOK_STAR_EQ) val = LLVMBuildMul(cg->builder, cur, val, "tmeq");
                else if (e->as.assign.op == TOK_SLASH_EQ) val = LLVMBuildSDiv(cg->builder, cur, val, "dveq");
            }
            if (LLVMTypeOf(val) != slot_elem_ty && LLVMGetTypeKind(slot_elem_ty) == LLVMPointerTypeKind &&
                LLVMGetTypeKind(LLVMTypeOf(val)) == LLVMPointerTypeKind) {
                val = LLVMBuildBitCast(cg->builder, val, slot_elem_ty, "pcast");
            }
            LLVMBuildStore(cg->builder, val, slot);
            return val;
        }
        case EXPR_ARRAY_LIT: {
            LLVMValueRef new_arr = get_or_declare_rt(cg, "nz_arr_new", i8ptr, (LLVMTypeRef[]){i64}, 1, false);
            LLVMValueRef push_fn = get_or_declare_rt(cg, "nz_arr_push", LLVMVoidTypeInContext(cg->ctx),
                                                     (LLVMTypeRef[]){i8ptr, i8ptr}, 2, false);
            LLVMValueRef box_i = get_or_declare_rt(cg, "nz_box_int", i8ptr, (LLVMTypeRef[]){i64}, 1, false);
            LLVMValueRef arr = LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(new_arr), new_arr,
                                              (LLVMValueRef[]){LLVMConstInt(i64, e->as.array_lit.count, false)}, 1, "arr");
            for (size_t i = 0; i < e->as.array_lit.count; i++) {
                LLVMValueRef item = gen_expr(cg, e->as.array_lit.items[i]);
                LLVMValueRef boxed = (LLVMTypeOf(item) == i64)
                                         ? LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(box_i), box_i, &item, 1, "bi")
                                         : LLVMBuildBitCast(cg->builder, item, i8ptr, "bp");
                LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(push_fn), push_fn,
                               (LLVMValueRef[]){arr, boxed}, 2, "");
            }
            return arr;
        }
        case EXPR_MAP_LIT: {
            LLVMValueRef new_m = get_or_declare_rt(cg, "nz_map_new", i8ptr, NULL, 0, false);
            LLVMValueRef set_m = get_or_declare_rt(cg, "nz_map_set", LLVMVoidTypeInContext(cg->ctx),
                                                   (LLVMTypeRef[]){i8ptr, i8ptr, i8ptr}, 3, false);
            LLVMValueRef box_i = get_or_declare_rt(cg, "nz_box_int", i8ptr, (LLVMTypeRef[]){i64}, 1, false);
            LLVMValueRef m = LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(new_m), new_m, NULL, 0, "map");
            for (size_t i = 0; i < e->as.map_lit.count; i++) {
                LLVMValueRef k = LLVMBuildGlobalStringPtr(cg->builder, e->as.map_lit.keys[i], "mk");
                LLVMValueRef v = gen_expr(cg, e->as.map_lit.values[i]);
                LLVMValueRef bv = (LLVMTypeOf(v) == i64)
                                      ? LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(box_i), box_i, &v, 1, "mbi")
                                      : LLVMBuildBitCast(cg->builder, v, i8ptr, "mbp");
                LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(set_m), set_m,
                               (LLVMValueRef[]){m, k, bv}, 3, "");
            }
            return m;
        }
        case EXPR_INDEX: {
            LLVMValueRef tgt = gen_expr(cg, e->as.index.target);
            LLVMValueRef idx = gen_expr(cg, e->as.index.index);
            NzType *tt = e->as.index.target->inferred_type;
            if (tt && tt->kind == TY_STRUCT) {
                LLVMValueRef k = (e->as.index.index->kind == EXPR_STRING)
                                     ? LLVMBuildGlobalStringPtr(cg->builder, e->as.index.index->as.str_val, "mk")
                                     : idx;
                LLVMValueRef gfn = get_or_declare_rt(cg, "nz_map_get", i8ptr, (LLVMTypeRef[]){i8ptr, i8ptr}, 2, false);
                LLVMValueRef rawv = LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(gfn), gfn,
                                                   (LLVMValueRef[]){tgt, k}, 2, "mget");
                if (e->inferred_type && e->inferred_type->kind == TY_INT) {
                    LLVMValueRef unb = get_or_declare_rt(cg, "nz_unbox_int", i64, (LLVMTypeRef[]){i8ptr}, 1, false);
                    return LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(unb), unb, &rawv, 1, "mui");
                }
                return rawv;
            }
            LLVMValueRef idx64 = LLVMBuildZExtOrTrunc(cg->builder, idx, i64, "idx64");
            LLVMValueRef afn = get_or_declare_rt(cg, "nz_arr_get", i8ptr, (LLVMTypeRef[]){i8ptr, i64}, 2, false);
            LLVMValueRef raw = LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(afn), afn,
                                              (LLVMValueRef[]){tgt, idx64}, 2, "aget");
            if (e->inferred_type && e->inferred_type->kind == TY_INT) {
                LLVMValueRef unb = get_or_declare_rt(cg, "nz_unbox_int", i64, (LLVMTypeRef[]){i8ptr}, 1, false);
                return LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(unb), unb, &raw, 1, "aui");
            }
            return raw;
        }
        case EXPR_MEMBER: {
            LLVMValueRef tgt = gen_expr(cg, e->as.member.target);
            NzType *tt = e->as.member.target->inferred_type;
            const char *m = e->as.member.member;
            if (strcmp(m, "length") == 0) {
                if (tt && tt->kind == TY_STRING) {
                    LLVMValueRef lfn = get_or_declare_rt(cg, "nz_str_len", i64, (LLVMTypeRef[]){i8ptr}, 1, false);
                    return LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(lfn), lfn, &tgt, 1, "slen");
                }
                LLVMValueRef alfn = get_or_declare_rt(cg, "nz_arr_len", i64, (LLVMTypeRef[]){i8ptr}, 1, false);
                return LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(alfn), alfn, &tgt, 1, "alen");
            }
            if (tt && tt->kind == TY_CLASS && tt->name) {
                CgClassInfo *ci = get_class_info(tt->name);
                if (ci) {
                    int fidx = get_class_field_index(ci->cls, m);
                    if (fidx >= 0) {
                        LLVMValueRef cptr = LLVMBuildBitCast(cg->builder, tgt, LLVMPointerType(ci->struct_ty, 0), "cptr");
                        LLVMValueRef fptr = LLVMBuildStructGEP2(cg->builder, ci->struct_ty, cptr, (unsigned)fidx, "fptr");
                        return LLVMBuildLoad2(cg->builder, LLVMStructGetTypeAtIndex(ci->struct_ty, (unsigned)fidx), fptr, m);
                    }
                    /* Zero-arg getter e.g. x.getNom */
                    char gname[256];
                    snprintf(gname, sizeof(gname), "nz_%s_%s", tt->name, m);
                    LLVMValueRef gfn = LLVMGetNamedFunction(cg->module, gname);
                    if (gfn) {
                        LLVMTypeRef ft = LLVMFunctionType(nz_to_llvm_type(cg, e->inferred_type), (LLVMTypeRef[]){i8ptr}, 1, false);
                        return LLVMBuildCall2(cg->builder, ft, gfn, &tgt, 1, "gcall");
                    }
                }
            }
            return LLVMConstInt(i64, 0, false);
        }
        case EXPR_CALL: {
            if (e->as.call.callee->kind == EXPR_IDENT) {
                const char *fn_name = e->as.call.callee->as.ident;
                if (strcmp(fn_name, "write") == 0) {
                    LLVMValueRef w_i64 = get_or_declare_rt(cg, "nz_write_int", LLVMVoidTypeInContext(cg->ctx), (LLVMTypeRef[]){i64}, 1, false);
                    LLVMValueRef w_str = get_or_declare_rt(cg, "nz_write_str", LLVMVoidTypeInContext(cg->ctx), (LLVMTypeRef[]){i8ptr}, 1, false);
                    LLVMValueRef w_dbl = get_or_declare_rt(cg, "nz_write_double", LLVMVoidTypeInContext(cg->ctx), (LLVMTypeRef[]){f64}, 1, false);
                    LLVMValueRef w_bl  = get_or_declare_rt(cg, "nz_write_bool", LLVMVoidTypeInContext(cg->ctx), (LLVMTypeRef[]){i1}, 1, false);
                    for (size_t i = 0; i < e->as.call.arg_count; i++) {
                        LLVMValueRef av = gen_expr(cg, e->as.call.args[i]);
                        NzType *at = e->as.call.args[i]->inferred_type;
                        if (at && at->kind == TY_STRING) {
                            LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(w_str), w_str, &av, 1, "");
                        } else if (at && at->kind == TY_DOUBLE) {
                            LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(w_dbl), w_dbl, &av, 1, "");
                        } else if (at && at->kind == TY_BOOL) {
                            LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(w_bl), w_bl, &av, 1, "");
                        } else {
                            LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(w_i64), w_i64, &av, 1, "");
                        }
                    }
                    return LLVMConstInt(i64, 0, false);
                }

                LLVMValueRef callee = LLVMGetNamedFunction(cg->module, fn_name);
                if (callee) {
                    size_t n = e->as.call.arg_count;
                    LLVMValueRef *argv = n ? (LLVMValueRef *)malloc(sizeof(LLVMValueRef) * n) : NULL;
                    for (size_t i = 0; i < n; i++) argv[i] = gen_expr(cg, e->as.call.args[i]);
                    LLVMValueRef res = LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(callee), callee, argv, (unsigned)n, "call");
                    free(argv);
                    return res;
                }
            } else if (e->as.call.callee->kind == EXPR_MEMBER) {
                NzExpr *mem_e = e->as.call.callee;
                LLVMValueRef obj = gen_expr(cg, mem_e->as.member.target);
                NzType *ot = mem_e->as.member.target->inferred_type;
                const char *mname = mem_e->as.member.member;

                if (ot && ot->kind == TY_ARRAY) {
                    if (strcmp(mname, "push") == 0 || strcmp(mname, "add") == 0) {
                        LLVMValueRef item = gen_expr(cg, e->as.call.args[0]);
                        LLVMValueRef box_i = get_or_declare_rt(cg, "nz_box_int", i8ptr, (LLVMTypeRef[]){i64}, 1, false);
                        LLVMValueRef pfn = get_or_declare_rt(cg, "nz_arr_push", LLVMVoidTypeInContext(cg->ctx),
                                                             (LLVMTypeRef[]){i8ptr, i8ptr}, 2, false);
                        LLVMValueRef b = (LLVMTypeOf(item) == i64)
                                             ? LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(box_i), box_i, &item, 1, "bi")
                                             : LLVMBuildBitCast(cg->builder, item, i8ptr, "bp");
                        LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(pfn), pfn, (LLVMValueRef[]){obj, b}, 2, "");
                        return LLVMConstInt(i64, 0, false);
                    }
                    if (strcmp(mname, "pop") == 0) {
                        LLVMValueRef popfn = get_or_declare_rt(cg, "nz_arr_pop", i8ptr, (LLVMTypeRef[]){i8ptr}, 1, false);
                        LLVMValueRef raw = LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(popfn), popfn, &obj, 1, "popv");
                        if (e->inferred_type && e->inferred_type->kind == TY_INT) {
                            LLVMValueRef unb = get_or_declare_rt(cg, "nz_unbox_int", i64, (LLVMTypeRef[]){i8ptr}, 1, false);
                            return LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(unb), unb, &raw, 1, "pui");
                        }
                        return raw;
                    }
                }

                if (ot && ot->kind == TY_CLASS && ot->name) {
                    CgClassInfo *ci = get_class_info(ot->name);
                    if (ci) {
                        /* Dispatch via vtable slot when present */
                        for (size_t vs = 0; vs < ci->vtable_method_count; vs++) {
                            if (strcmp(ci->vtable_method_names[vs], mname) == 0) {
                                LLVMValueRef cptr = LLVMBuildBitCast(cg->builder, obj, LLVMPointerType(ci->struct_ty, 0), "vc");
                                LLVMValueRef vt_ptr_slot = LLVMBuildStructGEP2(cg->builder, ci->struct_ty, cptr, 0, "vt_slot");
                                LLVMValueRef vt_ptr = LLVMBuildLoad2(cg->builder, LLVMPointerType(ci->vtable_ty, 0), vt_ptr_slot, "vt");
                                LLVMValueRef fn_slot = LLVMBuildStructGEP2(cg->builder, ci->vtable_ty, vt_ptr, (unsigned)vs, "vfn_slot");
                                LLVMValueRef fn_val = LLVMBuildLoad2(cg->builder, LLVMPointerType(i8ptr, 0), fn_slot, "vfn_raw");

                                unsigned argc = (unsigned)e->as.call.arg_count + 1;
                                LLVMTypeRef *ptys = (LLVMTypeRef *)malloc(sizeof(LLVMTypeRef) * argc);
                                LLVMValueRef *argv = (LLVMValueRef *)malloc(sizeof(LLVMValueRef) * argc);
                                ptys[0] = i8ptr;
                                argv[0] = obj;
                                for (unsigned k = 1; k < argc; k++) {
                                    argv[k] = gen_expr(cg, e->as.call.args[k - 1]);
                                    ptys[k] = LLVMTypeOf(argv[k]);
                                }
                                LLVMTypeRef rty = nz_to_llvm_type(cg, e->inferred_type);
                                LLVMTypeRef fty = LLVMFunctionType(rty, ptys, argc, false);
                                LLVMValueRef typed_fn = LLVMBuildBitCast(cg->builder, fn_val, LLVMPointerType(fty, 0), "vfn");
                                LLVMValueRef res = LLVMBuildCall2(cg->builder, fty, typed_fn, argv, argc, "vcall");
                                free(ptys);
                                free(argv);
                                return res;
                            }
                        }

                        char sym_m[256];
                        snprintf(sym_m, sizeof(sym_m), "nz_%s_%s", ot->name, mname);
                        LLVMValueRef mfn = LLVMGetNamedFunction(cg->module, sym_m);
                        if (mfn) {
                            unsigned argc = (unsigned)e->as.call.arg_count + 1;
                            LLVMValueRef *argv = (LLVMValueRef *)malloc(sizeof(LLVMValueRef) * argc);
                            argv[0] = obj;
                            for (unsigned k = 1; k < argc; k++) argv[k] = gen_expr(cg, e->as.call.args[k - 1]);
                            LLVMValueRef res = LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(mfn), mfn, argv, argc, "mcall");
                            free(argv);
                            return res;
                        }
                    }
                }
            }
            return LLVMConstInt(i64, 0, false);
        }
        case EXPR_CONSTRUCT: {
            const char *tname = e->as.construct.type_name;
            if (find_strct_ast(cg->prog, tname)) {
                LLVMValueRef nm = get_or_declare_rt(cg, "nz_map_new", i8ptr, NULL, 0, false);
                return LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(nm), nm, NULL, 0, "sinst");
            }
            CgClassInfo *ci = get_class_info(tname);
            if (!ci) return LLVMConstPointerNull(i8ptr);

            LLVMValueRef alloc_fn = get_or_declare_rt(cg, "nz_alloc_obj", i8ptr, (LLVMTypeRef[]){i64}, 1, false);
            LLVMValueRef sz = LLVMConstInt(i64, 64 + 8 * (ci->cls->field_count + 2), false);
            LLVMValueRef raw_obj = LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(alloc_fn), alloc_fn, &sz, 1, "obj");
            LLVMValueRef typed_obj = LLVMBuildBitCast(cg->builder, raw_obj, LLVMPointerType(ci->struct_ty, 0), "tobj");

            if (ci->vtable_global) {
                LLVMValueRef vt_slot = LLVMBuildStructGEP2(cg->builder, ci->struct_ty, typed_obj, 0, "init_vt");
                LLVMBuildStore(cg->builder, LLVMBuildBitCast(cg->builder, ci->vtable_global, i8ptr, "vt_p"), vt_slot);
            }

            /* Resolve matching constructor by argument count */
            NzMethodDecl *matched = NULL;
            for (size_t i = 0; i < ci->cls->ctor_count; i++) {
                if (ci->cls->constructors[i].param_count == e->as.construct.arg_count) {
                    matched = &ci->cls->constructors[i];
                    break;
                }
            }
            if (!matched && ci->cls->ctor_count > 0) {
                matched = &ci->cls->constructors[0];
            }
            if (matched) {
                char ctor_sym[256];
                snprintf(ctor_sym, sizeof(ctor_sym), "nz_%s_ctor_%zu", tname, matched->param_count);
                LLVMValueRef cfn = LLVMGetNamedFunction(cg->module, ctor_sym);
                if (cfn) {
                    unsigned argc = (unsigned)matched->param_count + 1;
                    LLVMValueRef *argv = (LLVMValueRef *)malloc(sizeof(LLVMValueRef) * argc);
                    argv[0] = raw_obj;
                    for (size_t p = 0; p < matched->param_count; p++) {
                        if (p < e->as.construct.arg_count) {
                            argv[p + 1] = gen_expr(cg, e->as.construct.args[p]);
                        } else if (matched->params[p].default_val) {
                            argv[p + 1] = gen_expr(cg, matched->params[p].default_val);
                        } else {
                            argv[p + 1] = LLVMConstInt(i64, 0, false);
                        }
                    }
                    LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(cfn), cfn, argv, argc, "");
                    free(argv);
                }
            }
            return raw_obj;
        }
    }
    return LLVMConstInt(i64, 0, false);
}

static void gen_stmt(NzCodegen *cg, NzStmt *st) {
    if (!st || cg->had_error) return;
    LLVMValueRef cur_fn = LLVMGetBasicBlockParent(LLVMGetInsertBlock(cg->builder));
    LLVMTypeRef i8ptr = LLVMPointerType(LLVMInt8TypeInContext(cg->ctx), 0);
    LLVMTypeRef i1 = LLVMInt1TypeInContext(cg->ctx);

    switch (st->kind) {
        case STMT_BLOCK: {
            CgVar *mark = g_vars;
            for (size_t i = 0; i < st->as.block.count; i++) {
                gen_stmt(cg, st->as.block.stmts[i]);
            }
            cg_pop_vars_to(mark);
            break;
        }
        case STMT_VAR_DECL: {
            LLVMTypeRef lty = nz_to_llvm_type(cg, st->as.var_decl.type);
            LLVMValueRef alloca_p = LLVMBuildAlloca(cg->builder, lty, st->as.var_decl.name);
            LLVMValueRef init_v = NULL;
            if (st->as.var_decl.init) {
                init_v = gen_expr(cg, st->as.var_decl.init);
            } else {
                /* Uninitialized defaults to null */
                if (LLVMGetTypeKind(lty) == LLVMPointerTypeKind) {
                    init_v = LLVMConstPointerNull(lty);
                } else {
                    init_v = LLVMConstInt(lty, 0, false);
                }
            }
            if (LLVMTypeOf(init_v) != lty && LLVMGetTypeKind(lty) == LLVMPointerTypeKind &&
                LLVMGetTypeKind(LLVMTypeOf(init_v)) == LLVMPointerTypeKind) {
                init_v = LLVMBuildBitCast(cg->builder, init_v, lty, "vinit_cast");
            }
            LLVMBuildStore(cg->builder, init_v, alloca_p);
            cg_push_var(st->as.var_decl.name, alloca_p, lty, st->as.var_decl.type);
            break;
        }
        case STMT_EXPR:
            gen_expr(cg, st->as.expr);
            break;
        case STMT_RETURN: {
            LLVMTypeRef fn_ret = LLVMGetReturnType(LLVMGlobalGetValueType(cur_fn));
            if (LLVMGetTypeKind(fn_ret) == LLVMVoidTypeKind) {
                if (st->as.ret_expr) gen_expr(cg, st->as.ret_expr);
                LLVMBuildRetVoid(cg->builder);
            } else {
                LLVMValueRef rv = st->as.ret_expr ? gen_expr(cg, st->as.ret_expr) : LLVMConstInt(fn_ret, 0, false);
                if (LLVMTypeOf(rv) != fn_ret && LLVMGetTypeKind(fn_ret) == LLVMPointerTypeKind &&
                    LLVMGetTypeKind(LLVMTypeOf(rv)) == LLVMPointerTypeKind) {
                    rv = LLVMBuildBitCast(cg->builder, rv, fn_ret, "rcast");
                }
                LLVMBuildRet(cg->builder, rv);
            }
            break;
        }
        case STMT_IF: {
            LLVMValueRef cond = gen_expr(cg, st->as.if_stmt.cond);
            if (LLVMTypeOf(cond) != i1) {
                cond = LLVMBuildICmp(cg->builder, LLVMIntNE, cond, LLVMConstInt(LLVMTypeOf(cond), 0, false), "ifcond");
            }
            LLVMBasicBlockRef then_bb = LLVMAppendBasicBlock(cur_fn, "then");
            LLVMBasicBlockRef else_bb = LLVMAppendBasicBlock(cur_fn, "else");
            LLVMBasicBlockRef merge_bb = LLVMAppendBasicBlock(cur_fn, "endif");
            LLVMBuildCondBr(cg->builder, cond, then_bb, st->as.if_stmt.else_branch ? else_bb : merge_bb);

            LLVMPositionBuilderAtEnd(cg->builder, then_bb);
            gen_stmt(cg, st->as.if_stmt.then_branch);
            if (!LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(cg->builder))) {
                LLVMBuildBr(cg->builder, merge_bb);
            }

            LLVMPositionBuilderAtEnd(cg->builder, else_bb);
            if (st->as.if_stmt.else_branch) {
                gen_stmt(cg, st->as.if_stmt.else_branch);
            }
            if (!LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(cg->builder))) {
                LLVMBuildBr(cg->builder, merge_bb);
            }

            LLVMPositionBuilderAtEnd(cg->builder, merge_bb);
            break;
        }
        case STMT_WHILE: {
            LLVMBasicBlockRef cond_bb = LLVMAppendBasicBlock(cur_fn, "while_cond");
            LLVMBasicBlockRef body_bb = LLVMAppendBasicBlock(cur_fn, "while_body");
            LLVMBasicBlockRef end_bb  = LLVMAppendBasicBlock(cur_fn, "while_end");
            LLVMBasicBlockRef prev_brk = g_break_block;
            g_break_block = end_bb;

            LLVMBuildBr(cg->builder, cond_bb);
            LLVMPositionBuilderAtEnd(cg->builder, cond_bb);
            LLVMValueRef c = gen_expr(cg, st->as.loop_stmt.cond);
            if (LLVMTypeOf(c) != i1) c = LLVMBuildICmp(cg->builder, LLVMIntNE, c, LLVMConstInt(LLVMTypeOf(c), 0, false), "wc");
            LLVMBuildCondBr(cg->builder, c, body_bb, end_bb);

            LLVMPositionBuilderAtEnd(cg->builder, body_bb);
            gen_stmt(cg, st->as.loop_stmt.body);
            if (!LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(cg->builder))) {
                LLVMBuildBr(cg->builder, cond_bb);
            }

            LLVMPositionBuilderAtEnd(cg->builder, end_bb);
            g_break_block = prev_brk;
            break;
        }
        case STMT_DO_WHILE: {
            LLVMBasicBlockRef body_bb = LLVMAppendBasicBlock(cur_fn, "dowhile_body");
            LLVMBasicBlockRef cond_bb = LLVMAppendBasicBlock(cur_fn, "dowhile_cond");
            LLVMBasicBlockRef end_bb  = LLVMAppendBasicBlock(cur_fn, "dowhile_end");
            LLVMBasicBlockRef prev_brk = g_break_block;
            g_break_block = end_bb;

            LLVMBuildBr(cg->builder, body_bb);
            LLVMPositionBuilderAtEnd(cg->builder, body_bb);
            gen_stmt(cg, st->as.loop_stmt.body);
            if (!LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(cg->builder))) {
                LLVMBuildBr(cg->builder, cond_bb);
            }

            LLVMPositionBuilderAtEnd(cg->builder, cond_bb);
            LLVMValueRef c = gen_expr(cg, st->as.loop_stmt.cond);
            if (LLVMTypeOf(c) != i1) c = LLVMBuildICmp(cg->builder, LLVMIntNE, c, LLVMConstInt(LLVMTypeOf(c), 0, false), "dwc");
            LLVMBuildCondBr(cg->builder, c, body_bb, end_bb);

            LLVMPositionBuilderAtEnd(cg->builder, end_bb);
            g_break_block = prev_brk;
            break;
        }
        case STMT_FOR: {
            CgVar *mark = g_vars;
            if (st->as.for_stmt.init) gen_stmt(cg, st->as.for_stmt.init);

            LLVMBasicBlockRef cond_bb = LLVMAppendBasicBlock(cur_fn, "for_cond");
            LLVMBasicBlockRef body_bb = LLVMAppendBasicBlock(cur_fn, "for_body");
            LLVMBasicBlockRef upd_bb  = LLVMAppendBasicBlock(cur_fn, "for_upd");
            LLVMBasicBlockRef end_bb  = LLVMAppendBasicBlock(cur_fn, "for_end");
            LLVMBasicBlockRef prev_brk = g_break_block;
            g_break_block = end_bb;

            LLVMBuildBr(cg->builder, cond_bb);
            LLVMPositionBuilderAtEnd(cg->builder, cond_bb);
            if (st->as.for_stmt.cond) {
                LLVMValueRef c = gen_expr(cg, st->as.for_stmt.cond);
                if (LLVMTypeOf(c) != i1) c = LLVMBuildICmp(cg->builder, LLVMIntNE, c, LLVMConstInt(LLVMTypeOf(c), 0, false), "fc");
                LLVMBuildCondBr(cg->builder, c, body_bb, end_bb);
            } else {
                LLVMBuildBr(cg->builder, body_bb);
            }

            LLVMPositionBuilderAtEnd(cg->builder, body_bb);
            gen_stmt(cg, st->as.for_stmt.body);
            if (!LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(cg->builder))) {
                LLVMBuildBr(cg->builder, upd_bb);
            }

            LLVMPositionBuilderAtEnd(cg->builder, upd_bb);
            if (st->as.for_stmt.update) gen_expr(cg, st->as.for_stmt.update);
            LLVMBuildBr(cg->builder, cond_bb);

            LLVMPositionBuilderAtEnd(cg->builder, end_bb);
            g_break_block = prev_brk;
            cg_pop_vars_to(mark);
            break;
        }
        case STMT_SELECT: {
            LLVMValueRef sv = gen_expr(cg, st->as.select_stmt.expr);
            LLVMBasicBlockRef end_bb = LLVMAppendBasicBlock(cur_fn, "select_end");
            LLVMBasicBlockRef prev_brk = g_break_block;
            g_break_block = end_bb;

            size_t ncases = st->as.select_stmt.case_count;
            LLVMBasicBlockRef *case_bbs = (LLVMBasicBlockRef *)malloc(sizeof(LLVMBasicBlockRef) * ncases);
            LLVMBasicBlockRef *test_bbs = (LLVMBasicBlockRef *)malloc(sizeof(LLVMBasicBlockRef) * ncases);
            for (size_t i = 0; i < ncases; i++) {
                case_bbs[i] = LLVMAppendBasicBlock(cur_fn, "case_body");
                test_bbs[i] = LLVMAppendBasicBlock(cur_fn, "case_test");
            }

            if (ncases > 0) LLVMBuildBr(cg->builder, test_bbs[0]);
            else LLVMBuildBr(cg->builder, end_bb);

            for (size_t i = 0; i < ncases; i++) {
                LLVMPositionBuilderAtEnd(cg->builder, test_bbs[i]);
                LLVMBasicBlockRef next_test = (i + 1 < ncases) ? test_bbs[i + 1] : end_bb;
                if (st->as.select_stmt.cases[i].match_expr) {
                    LLVMValueRef mv = gen_expr(cg, st->as.select_stmt.cases[i].match_expr);
                    LLVMValueRef eq = LLVMBuildICmp(cg->builder, LLVMIntEQ, sv, mv, "ceq");
                    LLVMBuildCondBr(cg->builder, eq, case_bbs[i], next_test);
                } else {
                    LLVMBuildBr(cg->builder, case_bbs[i]);
                }

                LLVMPositionBuilderAtEnd(cg->builder, case_bbs[i]);
                NzCaseClause *cl = &st->as.select_stmt.cases[i];
                for (size_t j = 0; j < cl->stmt_count; j++) {
                    gen_stmt(cg, cl->stmts[j]);
                }
                if (!LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(cg->builder))) {
                    LLVMBuildBr(cg->builder, cl->has_break ? end_bb : next_test);
                }
            }

            LLVMPositionBuilderAtEnd(cg->builder, end_bb);
            g_break_block = prev_brk;
            free(case_bbs);
            free(test_bbs);
            break;
        }
        case STMT_BREAK:
            if (g_break_block) LLVMBuildBr(cg->builder, g_break_block);
            break;
    }
    (void)i8ptr;
}

static void emit_function_ir(NzCodegen *cg, const char *sym_name, NzMethodDecl *fn, NzClassDecl *owner_cls) {
    LLVMTypeRef i8ptr = LLVMPointerType(LLVMInt8TypeInContext(cg->ctx), 0);
    unsigned extra = owner_cls ? 1 : 0;
    unsigned total_params = (unsigned)fn->param_count + extra;
    LLVMTypeRef *ptys = total_params ? (LLVMTypeRef *)malloc(sizeof(LLVMTypeRef) * total_params) : NULL;

    if (owner_cls) ptys[0] = i8ptr;
    for (size_t i = 0; i < fn->param_count; i++) {
        ptys[i + extra] = nz_to_llvm_type(cg, fn->params[i].type);
    }

    LLVMTypeRef ret_ty = nz_to_llvm_type(cg, fn->ret_type);
    LLVMTypeRef fty = LLVMFunctionType(ret_ty, ptys, total_params, false);
    LLVMValueRef llvm_fn = LLVMAddFunction(cg->module, sym_name, fty);
    free(ptys);

    if (!fn->body) return;

    LLVMBasicBlockRef entry = LLVMAppendBasicBlock(llvm_fn, "entry");
    LLVMPositionBuilderAtEnd(cg->builder, entry);

    CgVar *mark = g_vars;
    LLVMValueRef prev_this = g_this_val;
    NzClassDecl *prev_cls = g_this_cls;

    if (owner_cls) {
        g_this_val = LLVMGetParam(llvm_fn, 0);
        g_this_cls = owner_cls;
    } else {
        g_this_val = NULL;
        g_this_cls = NULL;
    }

    for (size_t i = 0; i < fn->param_count; i++) {
        LLVMValueRef pval = LLVMGetParam(llvm_fn, (unsigned)(i + extra));
        LLVMTypeRef pty = nz_to_llvm_type(cg, fn->params[i].type);
        LLVMValueRef alloca_p = LLVMBuildAlloca(cg->builder, pty, fn->params[i].name);
        LLVMBuildStore(cg->builder, pval, alloca_p);
        cg_push_var(fn->params[i].name, alloca_p, pty, fn->params[i].type);
    }

    gen_stmt(cg, fn->body);

    LLVMBasicBlockRef cur_bb = LLVMGetInsertBlock(cg->builder);
    if (!LLVMGetBasicBlockTerminator(cur_bb)) {
        if (LLVMGetTypeKind(ret_ty) == LLVMVoidTypeKind) {
            LLVMBuildRetVoid(cg->builder);
        } else if (LLVMGetTypeKind(ret_ty) == LLVMPointerTypeKind) {
            LLVMBuildRet(cg->builder, LLVMConstPointerNull(ret_ty));
        } else {
            LLVMBuildRet(cg->builder, LLVMConstInt(ret_ty, 0, false));
        }
    }

    g_this_val = prev_this;
    g_this_cls = prev_cls;
    cg_pop_vars_to(mark);
}

bool nz_codegen_run(NzCodegen *cg, NzProgram *prog, const char *module_name) {
    memset(cg, 0, sizeof(*cg));
    cg->ctx = LLVMContextCreate();
    cg->module = LLVMModuleCreateWithNameInContext(module_name, cg->ctx);
    cg->builder = LLVMCreateBuilderInContext(cg->ctx);
    cg->prog = prog;
    g_class_count = 0;
    g_classes = NULL;

    LLVMTypeRef i8ptr = LLVMPointerType(LLVMInt8TypeInContext(cg->ctx), 0);

    /* 1. Build class layouts & vtables */
    for (size_t i = 0; i < prog->decl_count; i++) {
        if (prog->decls[i]->kind == DECL_CLASS) {
            NzClassDecl *c = &prog->decls[i]->as.cls;
            unsigned ftotal = (unsigned)c->field_count + 1;
            LLVMTypeRef *ftys = (LLVMTypeRef *)malloc(sizeof(LLVMTypeRef) * ftotal);
            ftys[0] = i8ptr; /* vtable pointer */
            for (size_t f = 0; f < c->field_count; f++) {
                ftys[f + 1] = nz_to_llvm_type(cg, c->fields[f].type);
            }
            LLVMTypeRef st_ty = LLVMStructCreateNamed(cg->ctx, c->name);
            LLVMStructSetBody(st_ty, ftys, ftotal, false);
            free(ftys);

            size_t vcount = c->method_count > 0 ? c->method_count : 1;
            LLVMTypeRef *vt_slots = (LLVMTypeRef *)malloc(sizeof(LLVMTypeRef) * vcount);
            LLVMValueRef *vt_vals = (LLVMValueRef *)malloc(sizeof(LLVMValueRef) * vcount);
            char **vnames = (char **)malloc(sizeof(char *) * c->method_count);

            for (size_t m = 0; m < c->method_count; m++) {
                vt_slots[m] = i8ptr;
                char m_sym[256];
                snprintf(m_sym, sizeof(m_sym), "nz_%s_%s", c->name, c->methods[m].name);
                vt_vals[m] = LLVMConstPointerNull(i8ptr);
                vnames[m] = strdup(c->methods[m].name);
                (void)m_sym;
            }
            if (c->method_count == 0) {
                vt_slots[0] = i8ptr;
                vt_vals[0] = LLVMConstPointerNull(i8ptr);
            }

            char vt_ty_name[256];
            snprintf(vt_ty_name, sizeof(vt_ty_name), "%s_vtable", c->name);
            LLVMTypeRef vt_ty = LLVMStructCreateNamed(cg->ctx, vt_ty_name);
            LLVMStructSetBody(vt_ty, vt_slots, (unsigned)vcount, false);

            char vt_g_name[256];
            snprintf(vt_g_name, sizeof(vt_g_name), "nz_%s_vt_global", c->name);
            LLVMValueRef vt_glob = LLVMAddGlobal(cg->module, vt_ty, vt_g_name);
            LLVMSetInitializer(vt_glob, LLVMConstStructInContext(cg->ctx, vt_vals, (unsigned)vcount, false));

            g_classes = (CgClassInfo *)realloc(g_classes, sizeof(CgClassInfo) * (g_class_count + 1));
            g_classes[g_class_count].cls = c;
            g_classes[g_class_count].struct_ty = st_ty;
            g_classes[g_class_count].vtable_ty = vt_ty;
            g_classes[g_class_count].vtable_global = vt_glob;
            g_classes[g_class_count].vtable_method_names = vnames;
            g_classes[g_class_count].vtable_method_count = c->method_count;
            g_class_count++;

            free(vt_slots);
            free(vt_vals);
        }
    }

    /* 2. Emit class constructors & methods and populate vtable constants */
    for (size_t ci = 0; ci < g_class_count; ci++) {
        NzClassDecl *c = g_classes[ci].cls;
        for (size_t ct = 0; ct < c->ctor_count; ct++) {
            char c_sym[256];
            snprintf(c_sym, sizeof(c_sym), "nz_%s_ctor_%zu", c->name, c->constructors[ct].param_count);
            emit_function_ir(cg, c_sym, &c->constructors[ct], c);
        }
        LLVMValueRef *vt_init_vals = (LLVMValueRef *)malloc(sizeof(LLVMValueRef) *
                                     (g_classes[ci].vtable_method_count ? g_classes[ci].vtable_method_count : 1));
        for (size_t m = 0; m < c->method_count; m++) {
            char m_sym[256];
            snprintf(m_sym, sizeof(m_sym), "nz_%s_%s", c->name, c->methods[m].name);
            emit_function_ir(cg, m_sym, &c->methods[m], c);
            LLVMValueRef fn_ref = LLVMGetNamedFunction(cg->module, m_sym);
            vt_init_vals[m] = LLVMConstBitCast(fn_ref, i8ptr);
        }
        if (c->method_count == 0) {
            vt_init_vals[0] = LLVMConstPointerNull(i8ptr);
        }
        LLVMSetInitializer(g_classes[ci].vtable_global,
                           LLVMConstStructInContext(cg->ctx, vt_init_vals,
                                                  (unsigned)(g_classes[ci].vtable_method_count ? g_classes[ci].vtable_method_count : 1),
                                                  false));
        free(vt_init_vals);
    }

    /* 3. Emit top-level functions (including `void main()`) */
    for (size_t i = 0; i < prog->decl_count; i++) {
        if (prog->decls[i]->kind == DECL_FUNCTION) {
            NzMethodDecl *fn = &prog->decls[i]->as.fn;
            const char *fn_name = (strcmp(fn->name, "main") == 0) ? "nz_user_main" : fn->name;
            emit_function_ir(cg, fn_name, fn, NULL);
        }
    }

    /* Emit C ABI `main` wrapper calling `nz_user_main` */
    LLVMValueRef user_main = LLVMGetNamedFunction(cg->module, "nz_user_main");
    if (user_main) {
        LLVMTypeRef main_ty = LLVMFunctionType(LLVMInt32TypeInContext(cg->ctx), NULL, 0, false);
        LLVMValueRef c_main = LLVMAddFunction(cg->module, "main", main_ty);
        LLVMBasicBlockRef bb = LLVMAppendBasicBlock(c_main, "entry");
        LLVMPositionBuilderAtEnd(cg->builder, bb);
        LLVMBuildCall2(cg->builder, LLVMGlobalGetValueType(user_main), user_main, NULL, 0, "");
        LLVMBuildRet(cg->builder, LLVMConstInt(LLVMInt32TypeInContext(cg->ctx), 0, false));
    }

    char *err = NULL;
    if (LLVMVerifyModule(cg->module, LLVMReturnStatusAction, &err)) {
        snprintf(cg->error_msg, sizeof(cg->error_msg), "LLVM Module verification failed: %s", err ? err : "");
        LLVMDisposeMessage(err);
        cg->had_error = true;
        return false;
    }
    if (err) LLVMDisposeMessage(err);
    return true;
}

bool nz_codegen_emit_ir_file(NzCodegen *cg, const char *path) {
    char *err = NULL;
    if (LLVMPrintModuleToFile(cg->module, path, &err)) {
        snprintf(cg->error_msg, sizeof(cg->error_msg), "Failed to emit .ll: %s", err ? err : "");
        LLVMDisposeMessage(err);
        return false;
    }
    return true;
}

bool nz_codegen_emit_bc_file(NzCodegen *cg, const char *path) {
    if (LLVMWriteBitcodeToFile(cg->module, path) != 0) {
        snprintf(cg->error_msg, sizeof(cg->error_msg), "Failed to emit .bc to %s", path);
        return false;
    }
    return true;
}