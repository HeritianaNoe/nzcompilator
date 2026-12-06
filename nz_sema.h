#ifndef NZ_SEMA_H
#define NZ_SEMA_H

#include <stdbool.h>
#include "nz_ast.h"

typedef struct NzSymbol {
    char *name;
    NzType *type;
    bool is_const;
    bool is_initialized;
    struct NzSymbol *next;
} NzSymbol;

typedef struct {
    NzSymbol *symbols;
    NzClassDecl *current_class;
    NzType *current_return_type;
    NzProgram *prog;
    bool had_error;
    char error_msg[512];
} NzSema;

bool nz_sema_analyze(NzSema *sema, NzProgram *prog);

#endif /* NZ_SEMA_H */