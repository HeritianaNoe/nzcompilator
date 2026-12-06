#include "nz_parser.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

static void p_error(NzParser *p, const char *fmt, ...) {
    if (p->had_error) return;
    p->had_error = true;
    char buf[420];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    snprintf(p->error_msg, sizeof(p->error_msg), "Parse error at line %d: %s", p->current.line, buf);
}

static void advance(NzParser *p) {
    p->previous = p->current;
    p->current = nz_lexer_next(&p->lexer);
    if (p->current.kind == TOK_ERROR) {
        p_error(p, "Unexpected character '%.*s'", (int)p->current.length, p->current.start);
    }
}

static bool match(NzParser *p, NzTokenKind kind) {
    if (p->current.kind == kind) {
        advance(p);
        return true;
    }
    return false;
}

static bool expect(NzParser *p, NzTokenKind kind, const char *msg) {
    if (p->current.kind == kind) {
        advance(p);
        return true;
    }
    p_error(p, "%s (got '%.*s')", msg, (int)p->current.length, p->current.start);
    return false;
}

static char *tok_str(NzParser *p, NzToken t) {
    return nz_arena_strdup(p->arena, t.start, t.length);
}

static NzExpr *parse_expr(NzParser *p);
static NzStmt *parse_stmt(NzParser *p);
static NzStmt *parse_block(NzParser *p);

static NzType *parse_type(NzParser *p) {
    NzType *base = NULL;
    if (match(p, TOK_VOID)) {
        base = nz_type_new(p->arena, TY_VOID, NULL, NULL, false);
    } else if (match(p, TOK_INT)) {
        base = nz_type_new(p->arena, TY_INT, NULL, NULL, true);
    } else if (match(p, TOK_BOOL)) {
        base = nz_type_new(p->arena, TY_BOOL, NULL, NULL, true);
    } else if (match(p, TOK_DOUBLE)) {
        base = nz_type_new(p->arena, TY_DOUBLE, NULL, NULL, true);
    } else if (match(p, TOK_STRING)) {
        base = nz_type_new(p->arena, TY_STRING, NULL, NULL, true);
    } else if (p->current.kind == TOK_IDENT) {
        char *nm = tok_str(p, p->current);
        advance(p);
        base = nz_type_new(p->arena, TY_CLASS, nm, NULL, true);
    } else {
        p_error(p, "Expected type");
        return nz_type_new(p->arena, TY_VOID, NULL, NULL, false);
    }

    while (match(p, TOK_LBRACKET)) {
        if (!expect(p, TOK_RBRACKET, "Expected ']' in array type")) return base;
        base = nz_type_new(p->arena, TY_ARRAY, NULL, base, true);
    }
    return base;
}

static NzExpr *parse_primary(NzParser *p) {
    int line = p->current.line;
    if (p->current.kind == TOK_INT_LIT) {
        long long v = p->current.int_val;
        advance(p);
        NzExpr *e = nz_expr_new(p->arena, EXPR_INT, line);
        e->as.int_val = v;
        return e;
    }
    if (p->current.kind == TOK_FLOAT_LIT) {
        double v = p->current.float_val;
        advance(p);
        NzExpr *e = nz_expr_new(p->arena, EXPR_FLOAT, line);
        e->as.float_val = v;
        return e;
    }
    if (match(p, TOK_TRUE)) {
        NzExpr *e = nz_expr_new(p->arena, EXPR_BOOL, line);
        e->as.bool_val = true;
        return e;
    }
    if (match(p, TOK_FALSE)) {
        NzExpr *e = nz_expr_new(p->arena, EXPR_BOOL, line);
        e->as.bool_val = false;
        return e;
    }
    if (match(p, TOK_NULL)) {
        return nz_expr_new(p->arena, EXPR_NULL, line);
    }
    if (match(p, TOK_THIS)) {
        return nz_expr_new(p->arena, EXPR_THIS, line);
    }
    if (p->current.kind == TOK_STRING_LIT || p->current.kind == TOK_SINGLE_STR) {
        char *s = tok_str(p, p->current);
        advance(p);
        NzExpr *e = nz_expr_new(p->arena, EXPR_STRING, line);
        e->as.str_val = s;
        return e;
    }
    if (p->current.kind == TOK_IDENT) {
        char *name = tok_str(p, p->current);
        advance(p);
        if (p->current.kind == TOK_LPAREN && name[0] >= 'A' && name[0] <= 'Z') {
            /* Constructor invocation: Personne("Hery", 28) */
            advance(p);
            NzExpr **args = NULL;
            size_t count = 0;
            if (p->current.kind != TOK_RPAREN) {
                do {
                    NzExpr *arg = parse_expr(p);
                    args = (NzExpr **)realloc(args, sizeof(NzExpr *) * (count + 1));
                    args[count++] = arg;
                } while (match(p, TOK_COMMA));
            }
            expect(p, TOK_RPAREN, "Expected ')' after constructor arguments");
            NzExpr *e = nz_expr_new(p->arena, EXPR_CONSTRUCT, line);
            e->as.construct.type_name = name;
            e->as.construct.args = count ? (NzExpr **)nz_arena_alloc(p->arena, sizeof(NzExpr *) * count) : NULL;
            if (count) memcpy(e->as.construct.args, args, sizeof(NzExpr *) * count);
            free(args);
            e->as.construct.arg_count = count;
            return e;
        }
        NzExpr *e = nz_expr_new(p->arena, EXPR_IDENT, line);
        e->as.ident = name;
        return e;
    }
    if (match(p, TOK_LBRACKET)) {
        NzExpr **items = NULL;
        size_t count = 0;
        if (p->current.kind != TOK_RBRACKET) {
            do {
                NzExpr *it = parse_expr(p);
                items = (NzExpr **)realloc(items, sizeof(NzExpr *) * (count + 1));
                items[count++] = it;
            } while (match(p, TOK_COMMA));
        }
        expect(p, TOK_RBRACKET, "Expected ']' after array literal");
        NzExpr *e = nz_expr_new(p->arena, EXPR_ARRAY_LIT, line);
        e->as.array_lit.items = count ? (NzExpr **)nz_arena_alloc(p->arena, sizeof(NzExpr *) * count) : NULL;
        if (count) memcpy(e->as.array_lit.items, items, sizeof(NzExpr *) * count);
        free(items);
        e->as.array_lit.count = count;
        return e;
    }
    if (match(p, TOK_LBRACE)) {
        /* Map/structure literal: {"nom":"rakoto"; "age":23;} */
        char **keys = NULL;
        NzExpr **vals = NULL;
        size_t count = 0;
        while (p->current.kind != TOK_RBRACE && p->current.kind != TOK_EOF) {
            if (p->current.kind != TOK_STRING_LIT && p->current.kind != TOK_SINGLE_STR && p->current.kind != TOK_IDENT) {
                p_error(p, "Expected key in structure literal");
                break;
            }
            char *k = tok_str(p, p->current);
            advance(p);
            expect(p, TOK_COLON, "Expected ':' after key in structure literal");
            NzExpr *v = parse_expr(p);
            keys = (char **)realloc(keys, sizeof(char *) * (count + 1));
            vals = (NzExpr **)realloc(vals, sizeof(NzExpr *) * (count + 1));
            keys[count] = k;
            vals[count] = v;
            count++;
            if (!match(p, TOK_SEMI) && !match(p, TOK_COMMA)) {
                break;
            }
        }
        expect(p, TOK_RBRACE, "Expected '}' after structure literal");
        NzExpr *e = nz_expr_new(p->arena, EXPR_MAP_LIT, line);
        e->as.map_lit.keys = count ? (char **)nz_arena_alloc(p->arena, sizeof(char *) * count) : NULL;
        e->as.map_lit.values = count ? (NzExpr **)nz_arena_alloc(p->arena, sizeof(NzExpr *) * count) : NULL;
        if (count) {
            memcpy(e->as.map_lit.keys, keys, sizeof(char *) * count);
            memcpy(e->as.map_lit.values, vals, sizeof(NzExpr *) * count);
        }
        free(keys);
        free(vals);
        e->as.map_lit.count = count;
        return e;
    }
    if (match(p, TOK_LPAREN)) {
        NzExpr *inner = parse_expr(p);
        expect(p, TOK_RPAREN, "Expected ')'");
        return inner;
    }

    p_error(p, "Unexpected token in expression");
    NzExpr *fallback = nz_expr_new(p->arena, EXPR_NULL, line);
    advance(p);
    return fallback;
}

static NzExpr *parse_postfix(NzParser *p) {
    NzExpr *expr = parse_primary(p);
    for (;;) {
        int line = p->current.line;
        if (match(p, TOK_LPAREN)) {
            NzExpr **args = NULL;
            size_t count = 0;
            if (p->current.kind != TOK_RPAREN) {
                do {
                    NzExpr *a = parse_expr(p);
                    args = (NzExpr **)realloc(args, sizeof(NzExpr *) * (count + 1));
                    args[count++] = a;
                } while (match(p, TOK_COMMA));
            }
            expect(p, TOK_RPAREN, "Expected ')' after call arguments");
            NzExpr *c = nz_expr_new(p->arena, EXPR_CALL, line);
            c->as.call.callee = expr;
            c->as.call.args = count ? (NzExpr **)nz_arena_alloc(p->arena, sizeof(NzExpr *) * count) : NULL;
            if (count) memcpy(c->as.call.args, args, sizeof(NzExpr *) * count);
            free(args);
            c->as.call.arg_count = count;
            expr = c;
        } else if (match(p, TOK_LBRACKET)) {
            NzExpr *idx = parse_expr(p);
            expect(p, TOK_RBRACKET, "Expected ']' after index");
            NzExpr *ix = nz_expr_new(p->arena, EXPR_INDEX, line);
            ix->as.index.target = expr;
            ix->as.index.index = idx;
            expr = ix;
        } else if (match(p, TOK_DOT)) {
            if (p->current.kind != TOK_IDENT) {
                p_error(p, "Expected member name after '.'");
                break;
            }
            char *mem = tok_str(p, p->current);
            advance(p);
            NzExpr *m = nz_expr_new(p->arena, EXPR_MEMBER, line);
            m->as.member.target = expr;
            m->as.member.member = mem;
            expr = m;
        } else if (match(p, TOK_INC) || match(p, TOK_DEC)) {
            NzTokenKind op = p->previous.kind;
            NzExpr *u = nz_expr_new(p->arena, EXPR_UNARY, line);
            u->as.unary.op = op;
            u->as.unary.operand = expr;
            u->as.unary.postfix = true;
            expr = u;
        } else {
            break;
        }
    }
    return expr;
}

static NzExpr *parse_unary(NzParser *p) {
    int line = p->current.line;
    if (match(p, TOK_BANG) || match(p, TOK_MINUS) || match(p, TOK_TILDE) ||
        match(p, TOK_INC) || match(p, TOK_DEC)) {
        NzTokenKind op = p->previous.kind;
        NzExpr *operand = parse_unary(p);
        NzExpr *u = nz_expr_new(p->arena, EXPR_UNARY, line);
        u->as.unary.op = op;
        u->as.unary.operand = operand;
        u->as.unary.postfix = false;
        return u;
    }
    return parse_postfix(p);
}

static NzExpr *parse_mul(NzParser *p) {
    NzExpr *left = parse_unary(p);
    while (p->current.kind == TOK_STAR || p->current.kind == TOK_SLASH) {
        NzTokenKind op = p->current.kind;
        int line = p->current.line;
        advance(p);
        NzExpr *right = parse_unary(p);
        NzExpr *b = nz_expr_new(p->arena, EXPR_BINARY, line);
        b->as.binary.op = op;
        b->as.binary.left = left;
        b->as.binary.right = right;
        left = b;
    }
    return left;
}

static NzExpr *parse_add(NzParser *p) {
    NzExpr *left = parse_mul(p);
    while (p->current.kind == TOK_PLUS || p->current.kind == TOK_MINUS) {
        NzTokenKind op = p->current.kind;
        int line = p->current.line;
        advance(p);
        NzExpr *right = parse_mul(p);
        NzExpr *b = nz_expr_new(p->arena, EXPR_BINARY, line);
        b->as.binary.op = op;
        b->as.binary.left = left;
        b->as.binary.right = right;
        left = b;
    }
    return left;
}

static NzExpr *parse_shift(NzParser *p) {
    NzExpr *left = parse_add(p);
    while (p->current.kind == TOK_SHL || p->current.kind == TOK_SHR) {
        NzTokenKind op = p->current.kind;
        int line = p->current.line;
        advance(p);
        NzExpr *right = parse_add(p);
        NzExpr *b = nz_expr_new(p->arena, EXPR_BINARY, line);
        b->as.binary.op = op;
        b->as.binary.left = left;
        b->as.binary.right = right;
        left = b;
    }
    return left;
}

static NzExpr *parse_rel(NzParser *p) {
    NzExpr *left = parse_shift(p);
    while (p->current.kind == TOK_LT || p->current.kind == TOK_LTE ||
           p->current.kind == TOK_GT || p->current.kind == TOK_GTE) {
        NzTokenKind op = p->current.kind;
        int line = p->current.line;
        advance(p);
        NzExpr *right = parse_shift(p);
        NzExpr *b = nz_expr_new(p->arena, EXPR_BINARY, line);
        b->as.binary.op = op;
        b->as.binary.left = left;
        b->as.binary.right = right;
        left = b;
    }
    return left;
}

static NzExpr *parse_eq(NzParser *p) {
    NzExpr *left = parse_rel(p);
    while (p->current.kind == TOK_EQEQ || p->current.kind == TOK_NEQ) {
        NzTokenKind op = p->current.kind;
        int line = p->current.line;
        advance(p);
        NzExpr *right = parse_rel(p);
        NzExpr *b = nz_expr_new(p->arena, EXPR_BINARY, line);
        b->as.binary.op = op;
        b->as.binary.left = left;
        b->as.binary.right = right;
        left = b;
    }
    return left;
}

static NzExpr *parse_bit_and(NzParser *p) {
    NzExpr *left = parse_eq(p);
    while (match(p, TOK_AMP)) {
        int line = p->previous.line;
        NzExpr *right = parse_eq(p);
        NzExpr *b = nz_expr_new(p->arena, EXPR_BINARY, line);
        b->as.binary.op = TOK_AMP;
        b->as.binary.left = left;
        b->as.binary.right = right;
        left = b;
    }
    return left;
}

static NzExpr *parse_bit_xor(NzParser *p) {
    NzExpr *left = parse_bit_and(p);
    while (match(p, TOK_CARET)) {
        int line = p->previous.line;
        NzExpr *right = parse_bit_and(p);
        NzExpr *b = nz_expr_new(p->arena, EXPR_BINARY, line);
        b->as.binary.op = TOK_CARET;
        b->as.binary.left = left;
        b->as.binary.right = right;
        left = b;
    }
    return left;
}

static NzExpr *parse_bit_or(NzParser *p) {
    NzExpr *left = parse_bit_xor(p);
    while (match(p, TOK_PIPE)) {
        int line = p->previous.line;
        NzExpr *right = parse_bit_xor(p);
        NzExpr *b = nz_expr_new(p->arena, EXPR_BINARY, line);
        b->as.binary.op = TOK_PIPE;
        b->as.binary.left = left;
        b->as.binary.right = right;
        left = b;
    }
    return left;
}

static NzExpr *parse_log_and(NzParser *p) {
    NzExpr *left = parse_bit_or(p);
    while (match(p, TOK_AND)) {
        int line = p->previous.line;
        NzExpr *right = parse_bit_or(p);
        NzExpr *b = nz_expr_new(p->arena, EXPR_BINARY, line);
        b->as.binary.op = TOK_AND;
        b->as.binary.left = left;
        b->as.binary.right = right;
        left = b;
    }
    return left;
}

static NzExpr *parse_log_or(NzParser *p) {
    NzExpr *left = parse_log_and(p);
    while (match(p, TOK_OR)) {
        int line = p->previous.line;
        NzExpr *right = parse_log_and(p);
        NzExpr *b = nz_expr_new(p->arena, EXPR_BINARY, line);
        b->as.binary.op = TOK_OR;
        b->as.binary.left = left;
        b->as.binary.right = right;
        left = b;
    }
    return left;
}

static NzExpr *parse_ternary(NzParser *p) {
    NzExpr *cond = parse_log_or(p);
    if (match(p, TOK_QUESTION)) {
        int line = p->previous.line;
        NzExpr *t_expr = parse_expr(p);
        expect(p, TOK_COLON, "Expected ':' in ternary expression");
        NzExpr *f_expr = parse_expr(p);
        NzExpr *t = nz_expr_new(p->arena, EXPR_TERNARY, line);
        t->as.ternary.cond = cond;
        t->as.ternary.then_expr = t_expr;
        t->as.ternary.else_expr = f_expr;
        return t;
    }
    return cond;
}

static NzExpr *parse_assign(NzParser *p) {
    NzExpr *lhs = parse_ternary(p);
    if (p->current.kind == TOK_EQ || p->current.kind == TOK_PLUS_EQ ||
        p->current.kind == TOK_MINUS_EQ || p->current.kind == TOK_STAR_EQ ||
        p->current.kind == TOK_SLASH_EQ) {
        NzTokenKind op = p->current.kind;
        int line = p->current.line;
        advance(p);
        NzExpr *rhs = parse_assign(p);
        NzExpr *a = nz_expr_new(p->arena, EXPR_ASSIGN, line);
        a->as.assign.target = lhs;
        a->as.assign.op = op;
        a->as.assign.value = rhs;
        return a;
    }
    return lhs;
}

static NzExpr *parse_expr(NzParser *p) {
    return parse_assign(p);
}

static bool starts_type(NzParser *p) {
    NzTokenKind k = p->current.kind;
    if (k == TOK_INT || k == TOK_BOOL || k == TOK_DOUBLE || k == TOK_STRING) return true;
    if (k == TOK_IDENT) {
        /* Type name followed by identifier (e.g. `Personne pers = ...` or `int[] arr`) */
        NzLexer saved = p->lexer;
        NzToken cur = p->current;
        NzToken next = nz_lexer_next(&p->lexer);
        p->lexer = saved;
        p->current = cur;
        return (next.kind == TOK_IDENT || next.kind == TOK_LBRACKET);
    }
    return false;
}

static NzStmt *parse_var_decl_stmt(NzParser *p, bool is_const, bool expect_semi) {
    int line = p->current.line;
    NzType *ty = NULL;
    if (!is_const || starts_type(p)) {
        ty = parse_type(p);
    }
    if (p->current.kind != TOK_IDENT) {
        p_error(p, "Expected variable name");
        return nz_stmt_new(p->arena, STMT_EXPR, line);
    }
    char *name = tok_str(p, p->current);
    advance(p);

    NzExpr *init = NULL;
    if (match(p, TOK_EQ)) {
        init = parse_expr(p);
    }
    if (expect_semi) {
        expect(p, TOK_SEMI, "Expected ';' after variable declaration");
    }

    NzStmt *s = nz_stmt_new(p->arena, STMT_VAR_DECL, line);
    s->as.var_decl.type = ty;
    s->as.var_decl.name = name;
    s->as.var_decl.init = init;
    s->as.var_decl.is_const = is_const;
    return s;
}

static NzStmt *parse_block(NzParser *p) {
    int line = p->current.line;
    expect(p, TOK_LBRACE, "Expected '{'");
    NzStmt **stmts = NULL;
    size_t count = 0;
    while (p->current.kind != TOK_RBRACE && p->current.kind != TOK_EOF && !p->had_error) {
        NzStmt *st = parse_stmt(p);
        stmts = (NzStmt **)realloc(stmts, sizeof(NzStmt *) * (count + 1));
        stmts[count++] = st;
    }
    expect(p, TOK_RBRACE, "Expected '}'");
    NzStmt *b = nz_stmt_new(p->arena, STMT_BLOCK, line);
    b->as.block.stmts = count ? (NzStmt **)nz_arena_alloc(p->arena, sizeof(NzStmt *) * count) : NULL;
    if (count) memcpy(b->as.block.stmts, stmts, sizeof(NzStmt *) * count);
    free(stmts);
    b->as.block.count = count;
    return b;
}

static NzStmt *parse_stmt(NzParser *p) {
    int line = p->current.line;
    if (p->current.kind == TOK_LBRACE) {
        return parse_block(p);
    }
    if (match(p, TOK_CONST)) {
        return parse_var_decl_stmt(p, true, true);
    }
    if (starts_type(p)) {
        return parse_var_decl_stmt(p, false, true);
    }
    if (match(p, TOK_RETURN)) {
        NzStmt *s = nz_stmt_new(p->arena, STMT_RETURN, line);
        if (p->current.kind != TOK_SEMI) {
            s->as.ret_expr = parse_expr(p);
        }
        expect(p, TOK_SEMI, "Expected ';' after return");
        return s;
    }
    if (match(p, TOK_BREAK)) {
        expect(p, TOK_SEMI, "Expected ';' after break");
        return nz_stmt_new(p->arena, STMT_BREAK, line);
    }
    if (match(p, TOK_IF)) {
        expect(p, TOK_LPAREN, "Expected '(' after if");
        NzExpr *cond = parse_expr(p);
        expect(p, TOK_RPAREN, "Expected ')' after if condition");
        NzStmt *then_b = parse_stmt(p);
        NzStmt *else_b = NULL;
        if (match(p, TOK_ELSE)) {
            else_b = parse_stmt(p);
        }
        NzStmt *s = nz_stmt_new(p->arena, STMT_IF, line);
        s->as.if_stmt.cond = cond;
        s->as.if_stmt.then_branch = then_b;
        s->as.if_stmt.else_branch = else_b;
        return s;
    }
    if (match(p, TOK_WHILE)) {
        expect(p, TOK_LPAREN, "Expected '(' after while");
        NzExpr *cond = parse_expr(p);
        expect(p, TOK_RPAREN, "Expected ')' after while condition");
        NzStmt *body = parse_stmt(p);
        NzStmt *s = nz_stmt_new(p->arena, STMT_WHILE, line);
        s->as.loop_stmt.cond = cond;
        s->as.loop_stmt.body = body;
        return s;
    }
    if (match(p, TOK_DO)) {
        NzStmt *body = parse_stmt(p);
        expect(p, TOK_WHILE, "Expected 'while' after do body");
        expect(p, TOK_LPAREN, "Expected '(' after while");
        NzExpr *cond = parse_expr(p);
        expect(p, TOK_RPAREN, "Expected ')'");
        expect(p, TOK_SEMI, "Expected ';' after do-while");
        NzStmt *s = nz_stmt_new(p->arena, STMT_DO_WHILE, line);
        s->as.loop_stmt.body = body;
        s->as.loop_stmt.cond = cond;
        return s;
    }
    if (match(p, TOK_FOR)) {
        expect(p, TOK_LPAREN, "Expected '(' after for");
        NzStmt *init = NULL;
        if (!match(p, TOK_SEMI)) {
            if (match(p, TOK_CONST)) init = parse_var_decl_stmt(p, true, true);
            else if (starts_type(p)) init = parse_var_decl_stmt(p, false, true);
            else {
                NzExpr *ie = parse_expr(p);
                expect(p, TOK_SEMI, "Expected ';' in for init");
                init = nz_stmt_new(p->arena, STMT_EXPR, line);
                init->as.expr = ie;
            }
        }
        NzExpr *cond = NULL;
        if (p->current.kind != TOK_SEMI) {
            cond = parse_expr(p);
        }
        expect(p, TOK_SEMI, "Expected ';' after for condition");
        NzExpr *upd = NULL;
        if (p->current.kind != TOK_RPAREN) {
            upd = parse_expr(p);
        }
        expect(p, TOK_RPAREN, "Expected ')' after for clauses");
        NzStmt *body = parse_stmt(p);
        NzStmt *s = nz_stmt_new(p->arena, STMT_FOR, line);
        s->as.for_stmt.init = init;
        s->as.for_stmt.cond = cond;
        s->as.for_stmt.update = upd;
        s->as.for_stmt.body = body;
        return s;
    }
    if (match(p, TOK_SELECT)) {
        expect(p, TOK_LPAREN, "Expected '(' after select");
        NzExpr *sel_expr = parse_expr(p);
        expect(p, TOK_RPAREN, "Expected ')' after select expression");
        expect(p, TOK_LBRACE, "Expected '{' in select");
        NzCaseClause *cases = NULL;
        size_t case_count = 0;
        while (p->current.kind == TOK_CASE || p->current.kind == TOK_DEFAULT) {
            NzCaseClause cl;
            memset(&cl, 0, sizeof(cl));
            if (match(p, TOK_CASE)) {
                cl.match_expr = parse_expr(p);
            } else {
                advance(p); /* default */
                cl.match_expr = NULL;
            }
            expect(p, TOK_COLON, "Expected ':' after case/default");
            NzStmt **cstmts = NULL;
            size_t ccount = 0;
            while (p->current.kind != TOK_CASE && p->current.kind != TOK_DEFAULT &&
                   p->current.kind != TOK_RBRACE && p->current.kind != TOK_EOF) {
                NzStmt *cs = parse_stmt(p);
                if (cs->kind == STMT_BREAK) {
                    cl.has_break = true;
                    break;
                }
                cstmts = (NzStmt **)realloc(cstmts, sizeof(NzStmt *) * (ccount + 1));
                cstmts[ccount++] = cs;
            }
            cl.stmts = ccount ? (NzStmt **)nz_arena_alloc(p->arena, sizeof(NzStmt *) * ccount) : NULL;
            if (ccount) memcpy(cl.stmts, cstmts, sizeof(NzStmt *) * ccount);
            free(cstmts);
            cl.stmt_count = ccount;

            cases = (NzCaseClause *)realloc(cases, sizeof(NzCaseClause) * (case_count + 1));
            cases[case_count++] = cl;
        }
        expect(p, TOK_RBRACE, "Expected '}' after select");
        NzStmt *s = nz_stmt_new(p->arena, STMT_SELECT, line);
        s->as.select_stmt.expr = sel_expr;
        s->as.select_stmt.cases = case_count ? (NzCaseClause *)nz_arena_alloc(p->arena, sizeof(NzCaseClause) * case_count) : NULL;
        if (case_count) memcpy(s->as.select_stmt.cases, cases, sizeof(NzCaseClause) * case_count);
        free(cases);
        s->as.select_stmt.case_count = case_count;
        return s;
    }

    NzExpr *e = parse_expr(p);
    expect(p, TOK_SEMI, "Expected ';' after expression");
    NzStmt *s = nz_stmt_new(p->arena, STMT_EXPR, line);
    s->as.expr = e;
    return s;
}

static NzParam *parse_param_list(NzParser *p, size_t *out_count, bool allow_untyped) {
    expect(p, TOK_LPAREN, "Expected '('");
    NzParam *params = NULL;
    size_t count = 0;
    if (p->current.kind != TOK_RPAREN) {
        do {
            NzParam pm;
            memset(&pm, 0, sizeof(pm));
            if (allow_untyped && p->current.kind == TOK_IDENT) {
                /* Check if next token is ident or '=' or ',' or ')' */
                NzLexer saved = p->lexer;
                NzToken cur = p->current;
                NzToken nxt = nz_lexer_next(&p->lexer);
                p->lexer = saved;
                p->current = cur;
                if (nxt.kind == TOK_EQ || nxt.kind == TOK_COMMA || nxt.kind == TOK_RPAREN) {
                    pm.type = nz_type_new(p->arena, TY_INT, NULL, NULL, true);
                    pm.name = tok_str(p, p->current);
                    advance(p);
                } else {
                    pm.type = parse_type(p);
                    pm.name = tok_str(p, p->current);
                    advance(p);
                }
            } else {
                pm.type = parse_type(p);
                pm.name = tok_str(p, p->current);
                advance(p);
            }
            if (match(p, TOK_EQ)) {
                pm.default_val = parse_expr(p);
            }
            params = (NzParam *)realloc(params, sizeof(NzParam) * (count + 1));
            params[count++] = pm;
        } while (match(p, TOK_COMMA));
    }
    expect(p, TOK_RPAREN, "Expected ')'");
    NzParam *arr = count ? (NzParam *)nz_arena_alloc(p->arena, sizeof(NzParam) * count) : NULL;
    if (count) memcpy(arr, params, sizeof(NzParam) * count);
    free(params);
    *out_count = count;
    return arr;
}

static NzMethodDecl parse_method_or_ctor(NzParser *p, const char *class_name, bool is_ctor, bool is_iface) {
    NzMethodDecl md;
    memset(&md, 0, sizeof(md));

    if (!is_ctor) {
        md.ret_type = parse_type(p);
        if (p->current.kind != TOK_IDENT) {
            p_error(p, "Expected method name");
            return md;
        }
        md.name = tok_str(p, p->current);
        advance(p);
    } else {
        md.name = nz_arena_strdup(p->arena, class_name, strlen(class_name));
        md.ret_type = nz_type_new(p->arena, TY_CLASS, class_name, NULL, false);
        advance(p); /* consume class name */
    }

    if (p->current.kind == TOK_LPAREN) {
        md.params = parse_param_list(p, &md.param_count, is_ctor);
    }

    if (is_iface) {
        expect(p, TOK_SEMI, "Expected ';' in interface declaration");
        return md;
    }

    if (match(p, TOK_ARROW)) {
        /* Arrow getter/setter: string getNom => nom; or void setNom(string n) => nom = n; */
        int line = p->previous.line;
        NzExpr *rhs = parse_expr(p);
        expect(p, TOK_SEMI, "Expected ';' after arrow body");
        NzStmt *ret_or_ex = nz_stmt_new(p->arena, md.ret_type->kind == TY_VOID ? STMT_EXPR : STMT_RETURN, line);
        if (md.ret_type->kind == TY_VOID) ret_or_ex->as.expr = rhs;
        else ret_or_ex->as.ret_expr = rhs;

        NzStmt *blk = nz_stmt_new(p->arena, STMT_BLOCK, line);
        blk->as.block.stmts = (NzStmt **)nz_arena_alloc(p->arena, sizeof(NzStmt *));
        blk->as.block.stmts[0] = ret_or_ex;
        blk->as.block.count = 1;
        md.body = blk;

        if (strncmp(md.name, "get", 3) == 0 && md.param_count == 0) md.is_getter = true;
        if (strncmp(md.name, "set", 3) == 0 && md.param_count == 1) md.is_setter = true;
        return md;
    }

    md.body = parse_block(p);
    return md;
}

static NzInterfaceDecl parse_interface_decl(NzParser *p) {
    NzInterfaceDecl iface;
    memset(&iface, 0, sizeof(iface));
    expect(p, TOK_INTERFACE, "Expected 'interface'");
    iface.name = tok_str(p, p->current);
    advance(p);
    expect(p, TOK_LBRACE, "Expected '{'");

    NzMethodDecl *methods = NULL;
    size_t count = 0;
    while (p->current.kind != TOK_RBRACE && p->current.kind != TOK_EOF && !p->had_error) {
        NzMethodDecl m = parse_method_or_ctor(p, NULL, false, true);
        methods = (NzMethodDecl *)realloc(methods, sizeof(NzMethodDecl) * (count + 1));
        methods[count++] = m;
    }
    expect(p, TOK_RBRACE, "Expected '}'");
    iface.methods = count ? (NzMethodDecl *)nz_arena_alloc(p->arena, sizeof(NzMethodDecl) * count) : NULL;
    if (count) memcpy(iface.methods, methods, sizeof(NzMethodDecl) * count);
    free(methods);
    iface.method_count = count;
    return iface;
}

static NzStructDecl parse_struct_decl(NzParser *p) {
    NzStructDecl s;
    memset(&s, 0, sizeof(s));
    expect(p, TOK_STRUCT, "Expected 'struct'");
    s.name = tok_str(p, p->current);
    advance(p);
    expect(p, TOK_LBRACE, "Expected '{'");

    NzFieldDecl *fields = NULL;
    size_t count = 0;
    while (p->current.kind != TOK_RBRACE && p->current.kind != TOK_EOF && !p->had_error) {
        NzFieldDecl fd;
        memset(&fd, 0, sizeof(fd));
        fd.type = parse_type(p);
        fd.name = tok_str(p, p->current);
        advance(p);
        expect(p, TOK_SEMI, "Expected ';' after struct field");
        fields = (NzFieldDecl *)realloc(fields, sizeof(NzFieldDecl) * (count + 1));
        fields[count++] = fd;
    }
    expect(p, TOK_RBRACE, "Expected '}'");
    s.fields = count ? (NzFieldDecl *)nz_arena_alloc(p->arena, sizeof(NzFieldDecl) * count) : NULL;
    if (count) memcpy(s.fields, fields, sizeof(NzFieldDecl) * count);
    free(fields);
    s.field_count = count;
    return s;
}

static NzClassDecl parse_class_decl(NzParser *p) {
    NzClassDecl cls;
    memset(&cls, 0, sizeof(cls));
    expect(p, TOK_CLASS, "Expected 'class'");
    cls.name = tok_str(p, p->current);
    advance(p);

    if (match(p, TOK_EXTENDS)) {
        cls.super_name = tok_str(p, p->current);
        advance(p);
    }

    if (match(p, TOK_IMPLEMENTS)) {
        char **ifaces = NULL;
        size_t icount = 0;
        do {
            char *iname = tok_str(p, p->current);
            advance(p);
            ifaces = (char **)realloc(ifaces, sizeof(char *) * (icount + 1));
            ifaces[icount++] = iname;
        } while (match(p, TOK_COMMA));
        cls.interfaces = icount ? (char **)nz_arena_alloc(p->arena, sizeof(char *) * icount) : NULL;
        if (icount) memcpy(cls.interfaces, ifaces, sizeof(char *) * icount);
        free(ifaces);
        cls.interface_count = icount;
    }

    expect(p, TOK_LBRACE, "Expected '{'");

    NzFieldDecl *fields = NULL;
    size_t fcount = 0;
    NzMethodDecl *ctors = NULL;
    size_t ccount = 0;
    NzMethodDecl *methods = NULL;
    size_t mcount = 0;
    NzClassDecl **nested = NULL;
    size_t ncount = 0;

    while (p->current.kind != TOK_RBRACE && p->current.kind != TOK_EOF && !p->had_error) {
        if (p->current.kind == TOK_INTERFACE) {
            NzInterfaceDecl nif = parse_interface_decl(p);
            NzClassDecl *wrapper = (NzClassDecl *)nz_arena_alloc(p->arena, sizeof(NzClassDecl));
            wrapper->name = nif.name;
            wrapper->methods = nif.methods;
            wrapper->method_count = nif.method_count;
            nested = (NzClassDecl **)realloc(nested, sizeof(NzClassDecl *) * (ncount + 1));
            nested[ncount++] = wrapper;
            continue;
        }

        bool is_ov = match(p, TOK_OVERRIDE);
        bool is_cnst = match(p, TOK_CONST);

        if (p->current.kind == TOK_IDENT &&
            p->current.length == strlen(cls.name) &&
            memcmp(p->current.start, cls.name, p->current.length) == 0) {
            NzMethodDecl c = parse_method_or_ctor(p, cls.name, true, false);
            ctors = (NzMethodDecl *)realloc(ctors, sizeof(NzMethodDecl) * (ccount + 1));
            ctors[ccount++] = c;
            continue;
        }

        NzType *ty = parse_type(p);
        char *member_name = tok_str(p, p->current);
        advance(p);

        if (p->current.kind == TOK_LPAREN || p->current.kind == TOK_ARROW) {
            /* Method or arrow getter/setter */
            NzMethodDecl m;
            memset(&m, 0, sizeof(m));
            m.ret_type = ty;
            m.name = member_name;
            m.is_override = is_ov;
            if (p->current.kind == TOK_LPAREN) {
                m.params = parse_param_list(p, &m.param_count, false);
            }
            if (match(p, TOK_ARROW)) {
                int line = p->previous.line;
                NzExpr *rhs = parse_expr(p);
                expect(p, TOK_SEMI, "Expected ';' after arrow body");
                NzStmt *st = nz_stmt_new(p->arena, m.ret_type->kind == TY_VOID ? STMT_EXPR : STMT_RETURN, line);
                if (m.ret_type->kind == TY_VOID) st->as.expr = rhs;
                else st->as.ret_expr = rhs;
                NzStmt *blk = nz_stmt_new(p->arena, STMT_BLOCK, line);
                blk->as.block.stmts = (NzStmt **)nz_arena_alloc(p->arena, sizeof(NzStmt *));
                blk->as.block.stmts[0] = st;
                blk->as.block.count = 1;
                m.body = blk;
                if (strncmp(m.name, "get", 3) == 0 && m.param_count == 0) m.is_getter = true;
                if (strncmp(m.name, "set", 3) == 0 && m.param_count == 1) m.is_setter = true;
            } else {
                m.body = parse_block(p);
            }
            methods = (NzMethodDecl *)realloc(methods, sizeof(NzMethodDecl) * (mcount + 1));
            methods[mcount++] = m;
        } else {
            /* Field declaration */
            NzFieldDecl fd;
            memset(&fd, 0, sizeof(fd));
            fd.type = ty;
            fd.name = member_name;
            fd.is_const = is_cnst;
            if (match(p, TOK_EQ)) {
                fd.init_expr = parse_expr(p);
            }
            expect(p, TOK_SEMI, "Expected ';' after field declaration");
            fields = (NzFieldDecl *)realloc(fields, sizeof(NzFieldDecl) * (fcount + 1));
            fields[fcount++] = fd;
        }
    }

    expect(p, TOK_RBRACE, "Expected '}' after class body");

    cls.fields = fcount ? (NzFieldDecl *)nz_arena_alloc(p->arena, sizeof(NzFieldDecl) * fcount) : NULL;
    if (fcount) memcpy(cls.fields, fields, sizeof(NzFieldDecl) * fcount);
    free(fields);
    cls.field_count = fcount;

    cls.constructors = ccount ? (NzMethodDecl *)nz_arena_alloc(p->arena, sizeof(NzMethodDecl) * ccount) : NULL;
    if (ccount) memcpy(cls.constructors, ctors, sizeof(NzMethodDecl) * ccount);
    free(ctors);
    cls.ctor_count = ccount;

    cls.methods = mcount ? (NzMethodDecl *)nz_arena_alloc(p->arena, sizeof(NzMethodDecl) * mcount) : NULL;
    if (mcount) memcpy(cls.methods, methods, sizeof(NzMethodDecl) * mcount);
    free(methods);
    cls.method_count = mcount;

    cls.nested_interfaces = ncount ? (NzClassDecl **)nz_arena_alloc(p->arena, sizeof(NzClassDecl *) * ncount) : NULL;
    if (ncount) memcpy(cls.nested_interfaces, nested, sizeof(NzClassDecl *) * ncount);
    free(nested);
    cls.nested_iface_count = ncount;

    return cls;
}

bool nz_parse_program(NzParser *parser, NzArena *arena, const char *src, NzProgram *out_prog) {
    memset(parser, 0, sizeof(*parser));
    parser->arena = arena;
    nz_lexer_init(&parser->lexer, src);
    advance(parser);

    NzDecl **decls = NULL;
    size_t count = 0;

    while (parser->current.kind != TOK_EOF && !parser->had_error) {
        int line = parser->current.line;
        if (parser->current.kind == TOK_CLASS) {
            NzDecl *d = nz_decl_new(arena, DECL_CLASS, line);
            d->as.cls = parse_class_decl(parser);
            decls = (NzDecl **)realloc(decls, sizeof(NzDecl *) * (count + 1));
            decls[count++] = d;
        } else if (parser->current.kind == TOK_INTERFACE) {
            NzDecl *d = nz_decl_new(arena, DECL_INTERFACE, line);
            d->as.iface = parse_interface_decl(parser);
            decls = (NzDecl **)realloc(decls, sizeof(NzDecl *) * (count + 1));
            decls[count++] = d;
        } else if (parser->current.kind == TOK_STRUCT) {
            NzDecl *d = nz_decl_new(arena, DECL_STRUCT, line);
            d->as.strct = parse_struct_decl(parser);
            decls = (NzDecl **)realloc(decls, sizeof(NzDecl *) * (count + 1));
            decls[count++] = d;
        } else {
            NzDecl *d = nz_decl_new(arena, DECL_FUNCTION, line);
            d->as.fn = parse_method_or_ctor(parser, NULL, false, false);
            decls = (NzDecl **)realloc(decls, sizeof(NzDecl *) * (count + 1));
            decls[count++] = d;
        }
    }

    out_prog->decls = count ? (NzDecl **)nz_arena_alloc(arena, sizeof(NzDecl *) * count) : NULL;
    if (count) memcpy(out_prog->decls, decls, sizeof(NzDecl *) * count);
    free(decls);
    out_prog->decl_count = count;
    return !parser->had_error;
}