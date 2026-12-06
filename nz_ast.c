#include "nz_ast.h"
#include <stdlib.h>
#include <string.h>

void nz_arena_init(NzArena *arena, size_t block_size) {
    arena->head = NULL;
    arena->default_block_size = block_size > 0 ? block_size : 65536;
}

void *nz_arena_alloc(NzArena *arena, size_t size) {
    size_t aligned = (size + 7u) & ~7u;
    if (!arena->head || arena->head->used + aligned > arena->head->cap) {
        size_t cap = aligned > arena->default_block_size ? aligned * 2 : arena->default_block_size;
        NzArenaBlock *blk = (NzArenaBlock *)malloc(sizeof(NzArenaBlock) + cap);
        blk->next = arena->head;
        blk->cap = cap;
        blk->used = 0;
        arena->head = blk;
    }
    void *ptr = arena->head->data + arena->head->used;
    arena->head->used += aligned;
    memset(ptr, 0, aligned);
    return ptr;
}

char *nz_arena_strdup(NzArena *arena, const char *s, size_t len) {
    char *out = (char *)nz_arena_alloc(arena, len + 1);
    memcpy(out, s, len);
    out[len] = '\0';
    return out;
}

void nz_arena_free(NzArena *arena) {
    NzArenaBlock *cur = arena->head;
    while (cur) {
        NzArenaBlock *next = cur->next;
        free(cur);
        cur = next;
    }
    arena->head = NULL;
}

NzType *nz_type_new(NzArena *arena, NzTypeKind kind, const char *name, NzType *elem, bool nullable) {
    NzType *t = (NzType *)nz_arena_alloc(arena, sizeof(NzType));
    t->kind = kind;
    t->name = name ? nz_arena_strdup(arena, name, strlen(name)) : NULL;
    t->elem_type = elem;
    t->is_nullable = nullable;
    return t;
}

NzExpr *nz_expr_new(NzArena *arena, NzExprKind kind, int line) {
    NzExpr *e = (NzExpr *)nz_arena_alloc(arena, sizeof(NzExpr));
    e->kind = kind;
    e->line = line;
    return e;
}

NzStmt *nz_stmt_new(NzArena *arena, NzStmtKind kind, int line) {
    NzStmt *s = (NzStmt *)nz_arena_alloc(arena, sizeof(NzStmt));
    s->kind = kind;
    s->line = line;
    return s;
}

NzDecl *nz_decl_new(NzArena *arena, NzDeclKind kind, int line) {
    NzDecl *d = (NzDecl *)nz_arena_alloc(arena, sizeof(NzDecl));
    d->kind = kind;
    d->line = line;
    return d;
}