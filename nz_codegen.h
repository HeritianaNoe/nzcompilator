#ifndef NZ_CODEGEN_H
#define NZ_CODEGEN_H

#include <stdbool.h>
#include <llvm-c/Core.h>
#include "nz_ast.h"

typedef struct {
    LLVMContextRef ctx;
    LLVMModuleRef module;
    LLVMBuilderRef builder;
    NzProgram *prog;
    bool had_error;
    char error_msg[512];
} NzCodegen;

bool nz_codegen_run(NzCodegen *cg, NzProgram *prog, const char *module_name);
bool nz_codegen_emit_ir_file(NzCodegen *cg, const char *path);
bool nz_codegen_emit_bc_file(NzCodegen *cg, const char *path);

#endif /* NZ_CODEGEN_H */