#ifndef NZ_AST_H
#define NZ_AST_H

#include <stddef.h>
#include <stdbool.h>
#include "nz_lexer.h"

/* Arena Allocator */
typedef struct NzArenaBlock {
    struct NzArenaBlock *next;
    size_t cap;
    size_t used;
    unsigned char data[];
} NzArenaBlock;

typedef struct {
    NzArenaBlock *head;
    size_t default_block_size;
} NzArena;

void nz_arena_init(NzArena *arena, size_t block_size);
void *nz_arena_alloc(NzArena *arena, size_t size);
char *nz_arena_strdup(NzArena *arena, const char *s, size_t len);
void nz_arena_free(NzArena *arena);

/* Type System Representation */
typedef enum {
    TY_VOID,
    TY_INT,
    TY_BOOL,
    TY_DOUBLE,
    TY_STRING,
    TY_ARRAY,
    TY_STRUCT,
    TY_CLASS,
    TY_INTERFACE,
    TY_NULL
} NzTypeKind;

typedef struct NzType {
    NzTypeKind kind;
    char *name;               /* Struct/Class/Interface name if applicable */
    struct NzType *elem_type; /* For TY_ARRAY */
    bool is_nullable;         /* True by default when uninitialized or null */
} NzType;

/* Forward declarations */
typedef struct NzExpr NzExpr;
typedef struct NzStmt NzStmt;
typedef struct NzDecl NzDecl;

typedef struct {
    char *name;
    NzType *type;
    NzExpr *default_val; /* Optional default parameter value */
} NzParam;

typedef struct {
    char *name;
    NzType *ret_type;
    NzParam *params;
    size_t param_count;
    bool is_override;
    bool is_getter;    /* e.g. string getNom => nom; */
    bool is_setter;    /* e.g. void setNom(string n) => nom = n; */
    NzStmt *body;      /* NULL for interface method signature */
} NzMethodDecl;

typedef struct {
    char *name;
    NzType *type;
    NzExpr *init_expr;
    bool is_const;
} NzFieldDecl;

typedef struct {
    char **keys;
    NzExpr **values;
    size_t count;
} NzMapLiteral;

typedef enum {
    EXPR_INT,
    EXPR_FLOAT,
    EXPR_BOOL,
    EXPR_STRING,       /* Supports {expr} interpolation */
    EXPR_NULL,
    EXPR_THIS,
    EXPR_IDENT,
    EXPR_BINARY,
    EXPR_UNARY,
    EXPR_TERNARY,
    EXPR_ASSIGN,
    EXPR_ARRAY_LIT,
    EXPR_MAP_LIT,      /* {"nom":"rakoto"; "age":23;} */
    EXPR_INDEX,        /* arr[i] or map['nom'] */
    EXPR_MEMBER,       /* obj.field, obj.length, obj.getNom */
    EXPR_CALL,         /* fn(args), obj.method(args), obj.setNom("Tiana"), t.push(x) */
    EXPR_CONSTRUCT     /* Personne("Hery", 28) or map */
} NzExprKind;

struct NzExpr {
    NzExprKind kind;
    int line;
    NzType *inferred_type;
    bool is_const_val;
    union {
        long long int_val;
        double float_val;
        bool bool_val;
        char *str_val;
        char *ident;
        struct {
            NzTokenKind op;
            NzExpr *left;
            NzExpr *right;
        } binary;
        struct {
            NzTokenKind op;
            NzExpr *operand;
            bool postfix;
        } unary;
        struct {
            NzExpr *cond;
            NzExpr *then_expr;
            NzExpr *else_expr;
        } ternary;
        struct {
            NzExpr *target;
            NzTokenKind op; /* =, +=, -=, *=, /= */
            NzExpr *value;
        } assign;
        struct {
            NzExpr **items;
            size_t count;
        } array_lit;
        NzMapLiteral map_lit;
        struct {
            NzExpr *target;
            NzExpr *index;
        } index;
        struct {
            NzExpr *target;
            char *member;
        } member;
        struct {
            NzExpr *callee;
            NzExpr **args;
            size_t arg_count;
        } call;
        struct {
            char *type_name;
            NzExpr **args;
            size_t arg_count;
        } construct;
    } as;
};

typedef enum {
    STMT_BLOCK,
    STMT_VAR_DECL,
    STMT_EXPR,
    STMT_RETURN,
    STMT_IF,
    STMT_WHILE,
    STMT_DO_WHILE,
    STMT_FOR,
    STMT_SELECT,
    STMT_BREAK
} NzStmtKind;

typedef struct {
    NzExpr *match_expr; /* NULL for default */
    NzStmt **stmts;
    size_t stmt_count;
    bool has_break;
} NzCaseClause;

struct NzStmt {
    NzStmtKind kind;
    int line;
    union {
        struct {
            NzStmt **stmts;
            size_t count;
        } block;
        struct {
            NzType *type; /* NULL if inferred via `const x = ...` */
            char *name;
            NzExpr *init; /* NULL means uninitialized -> defaults to null */
            bool is_const;
        } var_decl;
        NzExpr *expr;
        NzExpr *ret_expr;
        struct {
            NzExpr *cond;
            NzStmt *then_branch;
            NzStmt *else_branch;
        } if_stmt;
        struct {
            NzExpr *cond;
            NzStmt *body;
        } loop_stmt;
        struct {
            NzStmt *init;
            NzExpr *cond;
            NzExpr *update;
            NzStmt *body;
        } for_stmt;
        struct {
            NzExpr *expr;
            NzCaseClause *cases;
            size_t case_count;
        } select_stmt;
    } as;
};

typedef enum {
    DECL_FUNCTION,
    DECL_CLASS,
    DECL_INTERFACE,
    DECL_STRUCT
} NzDeclKind;

typedef struct NzClassDecl {
    char *name;
    char *super_name;        /* Optional single inheritance (`extends`) */
    char **interfaces;       /* `implements` list */
    size_t interface_count;
    NzFieldDecl *fields;
    size_t field_count;
    NzMethodDecl *constructors;
    size_t ctor_count;
    NzMethodDecl *methods;
    size_t method_count;
    struct NzClassDecl **nested_interfaces; /* Interface declarations inside class */
    size_t nested_iface_count;
} NzClassDecl;

typedef struct {
    char *name;
    NzMethodDecl *methods;
    size_t method_count;
} NzInterfaceDecl;

typedef struct {
    char *name;
    NzFieldDecl *fields;
    size_t field_count;
} NzStructDecl;

struct NzDecl {
    NzDeclKind kind;
    int line;
    union {
        NzMethodDecl fn;
        NzClassDecl cls;
        NzInterfaceDecl iface;
        NzStructDecl strct;
    } as;
};

typedef struct {
    NzDecl **decls;
    size_t decl_count;
    NzArena arena;
} NzProgram;

NzType *nz_type_new(NzArena *arena, NzTypeKind kind, const char *name, NzType *elem, bool nullable);
NzExpr *nz_expr_new(NzArena *arena, NzExprKind kind, int line);
NzStmt *nz_stmt_new(NzArena *arena, NzStmtKind kind, int line);
NzDecl *nz_decl_new(NzArena *arena, NzDeclKind kind, int line);

#endif /* NZ_AST_H */