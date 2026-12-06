#include "nz_sema.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <stdarg.h>

static void s_error(NzSema *s, int line, const char *fmt, ...) {
    if (s->had_error) return;
    s->had_error = true;
    char buf[420];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    snprintf(s->error_msg, sizeof(s->error_msg), "Semantic error at line %d: %s", line, buf);
}

static bool starts_upper(const char *name) {
    return name && isupper((unsigned char)name[0]);
}

static NzSymbol *push_sym(NzSema *s, const char *name, NzType *type, bool is_const, bool init) {
    NzSymbol *sym = (NzSymbol *)malloc(sizeof(NzSymbol));
    sym->name = strdup(name);
    sym->type = type;
    sym->is_const = is_const;
    sym->is_initialized = init;
    sym->next = s->symbols;
    s->symbols = sym;
    return sym;
}

static NzSymbol *find_sym(NzSema *s, const char *name) {
    for (NzSymbol *cur = s->symbols; cur; cur = cur->next) {
        if (strcmp(cur->name, name) == 0) return cur;
    }
    return NULL;
}

static void pop_to(NzSema *s, NzSymbol *mark) {
    while (s->symbols != mark) {
        NzSymbol *tmp = s->symbols;
        s->symbols = tmp->next;
        free(tmp->name);
        free(tmp);
    }
}

static NzClassDecl *find_class(NzProgram *prog, const char *name) {
    for (size_t i = 0; i < prog->decl_count; i++) {
        if (prog->decls[i]->kind == DECL_CLASS && strcmp(prog->decls[i]->as.cls.name, name) == 0) {
            return &prog->decls[i]->as.cls;
        }
    }
    return NULL;
}

static NzInterfaceDecl *find_interface(NzProgram *prog, const char *name) {
    for (size_t i = 0; i < prog->decl_count; i++) {
        if (prog->decls[i]->kind == DECL_INTERFACE && strcmp(prog->decls[i]->as.iface.name, name) == 0) {
            return &prog->decls[i]->as.iface;
        }
        if (prog->decls[i]->kind == DECL_CLASS) {
            NzClassDecl *c = &prog->decls[i]->as.cls;
            for (size_t j = 0; j < c->nested_iface_count; j++) {
                if (strcmp(c->nested_interfaces[j]->name, name) == 0) {
                    static NzInterfaceDecl tmp;
                    tmp.name = c->nested_interfaces[j]->name;
                    tmp.methods = c->nested_interfaces[j]->methods;
                    tmp.method_count = c->nested_interfaces[j]->method_count;
                    return &tmp;
                }
            }
        }
    }
    return NULL;
}

static NzStructDecl *find_struct(NzProgram *prog, const char *name) {
    for (size_t i = 0; i < prog->decl_count; i++) {
        if (prog->decls[i]->kind == DECL_STRUCT && strcmp(prog->decls[i]->as.strct.name, name) == 0) {
            return &prog->decls[i]->as.strct;
        }
    }
    return NULL;
}

static NzType *make_ty(NzArena *a, NzTypeKind k, const char *nm, NzType *el, bool nul) {
    return nz_type_new(a, k, nm, el, nul);
}

static NzType *check_expr(NzSema *s, NzExpr *e);
static void check_stmt(NzSema *s, NzStmt *st);

static NzType *check_expr(NzSema *s, NzExpr *e) {
    if (!e) return make_ty(s->prog->arena, TY_VOID, NULL, NULL, false);
    NzArena *a = s->prog->arena;

    switch (e->kind) {
        case EXPR_INT:
            e->inferred_type = make_ty(a, TY_INT, NULL, NULL, false);
            return e->inferred_type;
        case EXPR_FLOAT:
            e->inferred_type = make_ty(a, TY_DOUBLE, NULL, NULL, false);
            return e->inferred_type;
        case EXPR_BOOL:
            e->inferred_type = make_ty(a, TY_BOOL, NULL, NULL, false);
            return e->inferred_type;
        case EXPR_STRING:
            e->inferred_type = make_ty(a, TY_STRING, NULL, NULL, false);
            return e->inferred_type;
        case EXPR_NULL:
            e->inferred_type = make_ty(a, TY_NULL, NULL, NULL, true);
            return e->inferred_type;
        case EXPR_THIS:
            if (!s->current_class) {
                s_error(s, e->line, "'this' used outside class");
                return make_ty(a, TY_VOID, NULL, NULL, false);
            }
            e->inferred_type = make_ty(a, TY_CLASS, s->current_class->name, NULL, false);
            return e->inferred_type;
        case EXPR_IDENT: {
            NzSymbol *sym = find_sym(s, e->as.ident);
            if (sym) {
                e->inferred_type = sym->type;
                e->is_const_val = sym->is_const;
                return e->inferred_type;
            }
            if (s->current_class) {
                for (size_t i = 0; i < s->current_class->field_count; i++) {
                    if (strcmp(s->current_class->fields[i].name, e->as.ident) == 0) {
                        e->inferred_type = s->current_class->fields[i].type;
                        e->is_const_val = s->current_class->fields[i].is_const;
                        return e->inferred_type;
                    }
                }
            }
            /* Allow direct function or class constructor identifier */
            e->inferred_type = make_ty(a, TY_INT, NULL, NULL, true);
            return e->inferred_type;
        }
        case EXPR_BINARY: {
            NzType *lt = check_expr(s, e->as.binary.left);
            NzType *rt = check_expr(s, e->as.binary.right);
            NzTokenKind op = e->as.binary.op;
            if (op == TOK_LT || op == TOK_LTE || op == TOK_GT || op == TOK_GTE ||
                op == TOK_EQEQ || op == TOK_NEQ || op == TOK_AND || op == TOK_OR) {
                e->inferred_type = make_ty(a, TY_BOOL, NULL, NULL, false);
                return e->inferred_type;
            }
            if (op == TOK_PLUS && (lt->kind == TY_STRING || rt->kind == TY_STRING)) {
                e->inferred_type = make_ty(a, TY_STRING, NULL, NULL, false);
                return e->inferred_type;
            }
            if (lt->kind == TY_DOUBLE || rt->kind == TY_DOUBLE) {
                e->inferred_type = make_ty(a, TY_DOUBLE, NULL, NULL, false);
            } else {
                e->inferred_type = make_ty(a, TY_INT, NULL, NULL, false);
            }
            return e->inferred_type;
        }
        case EXPR_UNARY: {
            NzType *ot = check_expr(s, e->as.unary.operand);
            if (e->as.unary.op == TOK_BANG) {
                e->inferred_type = make_ty(a, TY_BOOL, NULL, NULL, false);
            } else {
                e->inferred_type = ot;
            }
            return e->inferred_type;
        }
        case EXPR_TERNARY: {
            check_expr(s, e->as.ternary.cond);
            NzType *tt = check_expr(s, e->as.ternary.then_expr);
            check_expr(s, e->as.ternary.else_expr);
            e->inferred_type = tt;
            return e->inferred_type;
        }
        case EXPR_ASSIGN: {
            NzExpr *tgt = e->as.assign.target;
            if (tgt->kind == EXPR_IDENT) {
                NzSymbol *sym = find_sym(s, tgt->as.ident);
                if (sym && sym->is_const) {
                    s_error(s, e->line, "Cannot reassign constant '%s'", tgt->as.ident);
                }
                if (sym) sym->is_initialized = true;
            } else if (tgt->kind == EXPR_MEMBER && tgt->as.member.target->kind == EXPR_THIS && s->current_class) {
                for (size_t i = 0; i < s->current_class->field_count; i++) {
                    if (strcmp(s->current_class->fields[i].name, tgt->as.member.member) == 0 &&
                        s->current_class->fields[i].is_const) {
                        s_error(s, e->line, "Cannot reassign const field '%s'", tgt->as.member.member);
                    }
                }
            }
            NzType *tt = check_expr(s, tgt);
            NzType *vt = check_expr(s, e->as.assign.value);
            e->inferred_type = (tt->kind != TY_VOID) ? tt : vt;
            return e->inferred_type;
        }
        case EXPR_ARRAY_LIT: {
            NzType *elem = make_ty(a, TY_INT, NULL, NULL, false);
            if (e->as.array_lit.count > 0) {
                elem = check_expr(s, e->as.array_lit.items[0]);
                for (size_t i = 1; i < e->as.array_lit.count; i++) {
                    check_expr(s, e->as.array_lit.items[i]);
                }
            }
            e->inferred_type = make_ty(a, TY_ARRAY, NULL, elem, false);
            return e->inferred_type;
        }
        case EXPR_MAP_LIT: {
            for (size_t i = 0; i < e->as.map_lit.count; i++) {
                check_expr(s, e->as.map_lit.values[i]);
            }
            e->inferred_type = make_ty(a, TY_STRUCT, "map", NULL, false);
            return e->inferred_type;
        }
        case EXPR_INDEX: {
            NzType *tt = check_expr(s, e->as.index.target);
            check_expr(s, e->as.index.index);
            if (tt->kind == TY_ARRAY && tt->elem_type) {
                e->inferred_type = tt->elem_type;
                return e->inferred_type;
            }
            e->inferred_type = make_ty(a, TY_INT, NULL, NULL, true);
            return e->inferred_type;
        }
        case EXPR_MEMBER: {
            NzType *tt = check_expr(s, e->as.member.target);
            const char *m = e->as.member.member;
            if (strcmp(m, "length") == 0) {
                e->inferred_type = make_ty(a, TY_INT, NULL, NULL, false);
                return e->inferred_type;
            }
            if (tt->kind == TY_STRUCT && tt->name) {
                NzStructDecl *sd = find_struct(s->prog, tt->name);
                if (sd) {
                    for (size_t i = 0; i < sd->field_count; i++) {
                        if (strcmp(sd->fields[i].name, m) == 0) {
                            e->inferred_type = sd->fields[i].type;
                            return e->inferred_type;
                        }
                    }
                }
            }
            if (tt->kind == TY_CLASS && tt->name) {
                NzClassDecl *cd = find_class(s->prog, tt->name);
                while (cd) {
                    for (size_t i = 0; i < cd->field_count; i++) {
                        if (strcmp(cd->fields[i].name, m) == 0) {
                            e->inferred_type = cd->fields[i].type;
                            return e->inferred_type;
                        }
                    }
                    for (size_t i = 0; i < cd->method_count; i++) {
                        if (strcmp(cd->methods[i].name, m) == 0 && cd->methods[i].is_getter) {
                            e->inferred_type = cd->methods[i].ret_type;
                            return e->inferred_type;
                        }
                    }
                    cd = cd->super_name ? find_class(s->prog, cd->super_name) : NULL;
                }
            }
            e->inferred_type = make_ty(a, TY_INT, NULL, NULL, true);
            return e->inferred_type;
        }
        case EXPR_CALL: {
            for (size_t i = 0; i < e->as.call.arg_count; i++) {
                check_expr(s, e->as.call.args[i]);
            }
            if (e->as.call.callee->kind == EXPR_IDENT) {
                const char *fn = e->as.call.callee->as.ident;
                if (strcmp(fn, "write") == 0) {
                    e->inferred_type = make_ty(a, TY_VOID, NULL, NULL, false);
                    return e->inferred_type;
                }
                for (size_t i = 0; i < s->prog->decl_count; i++) {
                    if (s->prog->decls[i]->kind == DECL_FUNCTION &&
                        strcmp(s->prog->decls[i]->as.fn.name, fn) == 0) {
                        e->inferred_type = s->prog->decls[i]->as.fn.ret_type;
                        return e->inferred_type;
                    }
                }
            } else if (e->as.call.callee->kind == EXPR_MEMBER) {
                NzType *obj_t = check_expr(s, e->as.call.callee->as.member.target);
                const char *mname = e->as.call.callee->as.member.member;
                if (obj_t->kind == TY_ARRAY) {
                    if (strcmp(mname, "pop") == 0 && obj_t->elem_type) {
                        e->inferred_type = obj_t->elem_type;
                        return e->inferred_type;
                    }
                    if (strcmp(mname, "push") == 0 || strcmp(mname, "add") == 0) {
                        e->inferred_type = make_ty(a, TY_VOID, NULL, NULL, false);
                        return e->inferred_type;
                    }
                }
                if (obj_t->kind == TY_CLASS && obj_t->name) {
                    NzClassDecl *cd = find_class(s->prog, obj_t->name);
                    while (cd) {
                        for (size_t i = 0; i < cd->method_count; i++) {
                            if (strcmp(cd->methods[i].name, mname) == 0) {
                                e->inferred_type = cd->methods[i].ret_type;
                                return e->inferred_type;
                            }
                        }
                        cd = cd->super_name ? find_class(s->prog, cd->super_name) : NULL;
                    }
                }
            }
            e->inferred_type = make_ty(a, TY_INT, NULL, NULL, true);
            return e->inferred_type;
        }
        case EXPR_CONSTRUCT: {
            for (size_t i = 0; i < e->as.construct.arg_count; i++) {
                check_expr(s, e->as.construct.args[i]);
            }
            const char *tname = e->as.construct.type_name;
            if (find_struct(s->prog, tname)) {
                e->inferred_type = make_ty(a, TY_STRUCT, tname, NULL, false);
                return e->inferred_type;
            }
            if (!find_class(s->prog, tname)) {
                s_error(s, e->line, "Unknown class or struct '%s'", tname);
            }
            e->inferred_type = make_ty(a, TY_CLASS, tname, NULL, false);
            return e->inferred_type;
        }
    }
    return make_ty(a, TY_VOID, NULL, NULL, false);
}

static void check_stmt(NzSema *s, NzStmt *st) {
    if (!st || s->had_error) return;
    NzArena *a = s->prog->arena;

    switch (st->kind) {
        case STMT_BLOCK: {
            NzSymbol *mark = s->symbols;
            for (size_t i = 0; i < st->as.block.count; i++) {
                check_stmt(s, st->as.block.stmts[i]);
            }
            pop_to(s, mark);
            break;
        }
        case STMT_VAR_DECL: {
            NzType *init_t = NULL;
            if (st->as.var_decl.init) {
                init_t = check_expr(s, st->as.var_decl.init);
            }
            NzType *final_t = st->as.var_decl.type;
            if (!final_t) {
                final_t = init_t ? init_t : make_ty(a, TY_INT, NULL, NULL, true);
                st->as.var_decl.type = final_t;
            }
            bool initialized = (st->as.var_decl.init != NULL);
            if (!initialized) {
                final_t->is_nullable = true;
            }
            push_sym(s, st->as.var_decl.name, final_t, st->as.var_decl.is_const, initialized);
            break;
        }
        case STMT_EXPR:
            check_expr(s, st->as.expr);
            break;
        case STMT_RETURN:
            if (st->as.ret_expr) check_expr(s, st->as.ret_expr);
            break;
        case STMT_IF:
            check_expr(s, st->as.if_stmt.cond);
            check_stmt(s, st->as.if_stmt.then_branch);
            if (st->as.if_stmt.else_branch) check_stmt(s, st->as.if_stmt.else_branch);
            break;
        case STMT_WHILE:
        case STMT_DO_WHILE:
            check_expr(s, st->as.loop_stmt.cond);
            check_stmt(s, st->as.loop_stmt.body);
            break;
        case STMT_FOR: {
            NzSymbol *mark = s->symbols;
            if (st->as.for_stmt.init) check_stmt(s, st->as.for_stmt.init);
            if (st->as.for_stmt.cond) check_expr(s, st->as.for_stmt.cond);
            if (st->as.for_stmt.update) check_expr(s, st->as.for_stmt.update);
            check_stmt(s, st->as.for_stmt.body);
            pop_to(s, mark);
            break;
        }
        case STMT_SELECT:
            check_expr(s, st->as.select_stmt.expr);
            for (size_t i = 0; i < st->as.select_stmt.case_count; i++) {
                NzCaseClause *cl = &st->as.select_stmt.cases[i];
                if (cl->match_expr) check_expr(s, cl->match_expr);
                for (size_t j = 0; j < cl->stmt_count; j++) {
                    check_stmt(s, cl->stmts[j]);
                }
            }
            break;
        case STMT_BREAK:
            break;
    }
}

static void check_method(NzSema *s, NzMethodDecl *m, NzClassDecl *cls) {
    NzSymbol *mark = s->symbols;
    s->current_class = cls;
    s->current_return_type = m->ret_type;

    if (m->is_override && cls) {
        bool found_base = false;
        NzClassDecl *sup = cls->super_name ? find_class(s->prog, cls->super_name) : NULL;
        while (sup && !found_base) {
            for (size_t i = 0; i < sup->method_count; i++) {
                if (strcmp(sup->methods[i].name, m->name) == 0) { found_base = true; break; }
            }
            sup = sup->super_name ? find_class(s->prog, sup->super_name) : NULL;
        }
        for (size_t i = 0; i < cls->interface_count && !found_base; i++) {
            NzInterfaceDecl *ifc = find_interface(s->prog, cls->interfaces[i]);
            if (ifc) {
                for (size_t j = 0; j < ifc->method_count; j++) {
                    if (strcmp(ifc->methods[j].name, m->name) == 0) { found_base = true; break; }
                }
            }
        }
        if (!found_base) {
            s_error(s, 1, "Method '%s' marked override in '%s' does not override a parent or interface method",
                    m->name, cls->name);
        }
    }

    for (size_t i = 0; i < m->param_count; i++) {
        if (m->params[i].default_val) check_expr(s, m->params[i].default_val);
        push_sym(s, m->params[i].name, m->params[i].type, false, true);
    }
    if (m->body) check_stmt(s, m->body);
    pop_to(s, mark);
    s->current_class = NULL;
}

bool nz_sema_analyze(NzSema *s, NzProgram *prog) {
    memset(s, 0, sizeof(*s));
    s->prog = prog;

    for (size_t i = 0; i < prog->decl_count && !s->had_error; i++) {
        NzDecl *d = prog->decls[i];
        if (d->kind == DECL_CLASS) {
            NzClassDecl *c = &d->as.cls;
            if (!starts_upper(c->name)) {
                s_error(s, d->line, "Class name '%s' must start with an uppercase letter [A-Z]", c->name);
                return false;
            }
            for (size_t j = 0; j < c->nested_iface_count; j++) {
                if (!starts_upper(c->nested_interfaces[j]->name)) {
                    s_error(s, d->line, "Interface name '%s' must start with an uppercase letter [A-Z]",
                            c->nested_interfaces[j]->name);
                    return false;
                }
            }
        } else if (d->kind == DECL_INTERFACE) {
            if (!starts_upper(d->as.iface.name)) {
                s_error(s, d->line, "Interface name '%s' must start with an uppercase letter [A-Z]",
                        d->as.iface.name);
                return false;
            }
        }
    }

    /* Check interface conformance & analyze declarations */
    for (size_t i = 0; i < prog->decl_count && !s->had_error; i++) {
        NzDecl *d = prog->decls[i];
        if (d->kind == DECL_FUNCTION) {
            check_method(s, &d->as.fn, NULL);
        } else if (d->kind == DECL_CLASS) {
            NzClassDecl *c = &d->as.cls;
            for (size_t ic = 0; ic < c->interface_count; ic++) {
                NzInterfaceDecl *ifc = find_interface(prog, c->interfaces[ic]);
                if (!ifc) {
                    s_error(s, d->line, "Unknown interface '%s'", c->interfaces[ic]);
                    break;
                }
                for (size_t im = 0; im < ifc->method_count; im++) {
                    bool implemented = false;
                    for (size_t cm = 0; cm < c->method_count; cm++) {
                        if (strcmp(c->methods[cm].name, ifc->methods[im].name) == 0) {
                            if (!c->methods[cm].is_override) {
                                s_error(s, d->line, "Method '%s' implementing interface '%s' must use 'override'",
                                        c->methods[cm].name, ifc->name);
                            }
                            implemented = true;
                            break;
                        }
                    }
                    if (!implemented) {
                        s_error(s, d->line, "Class '%s' does not implement interface method '%s'",
                                c->name, ifc->methods[im].name);
                    }
                }
            }
            for (size_t ct = 0; ct < c->ctor_count && !s->had_error; ct++) {
                check_method(s, &c->constructors[ct], c);
            }
            for (size_t mt = 0; mt < c->method_count && !s->had_error; mt++) {
                check_method(s, &c->methods[mt], c);
            }
        }
    }

    return !s->had_error;
}