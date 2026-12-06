#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "nz_lexer.h"
#include "nz_ast.h"
#include "nz_parser.h"
#include "nz_sema.h"
#include "nz_codegen.h"

static char *read_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        perror("fopen");
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    rewind(f);
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    size_t rd = fread(buf, 1, (size_t)sz, f);
    buf[rd] = '\0';
    fclose(f);
    return buf;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "Usage: %s <file.nz> [-o out.ll] [--bc out.bc]\n", argv[0]);
        return 1;
    }

    const char *input_path = argv[1];
    const char *ll_path = "output.ll";
    const char *bc_path = NULL;

    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
            ll_path = argv[++i];
        } else if (strcmp(argv[i], "--bc") == 0 && i + 1 < argc) {
            bc_path = argv[++i];
        }
    }

    char *src = read_file(input_path);
    if (!src) return 1;

    NzProgram prog;
    memset(&prog, 0, sizeof(prog));
    nz_arena_init(&prog.arena, 65536);

    NzParser parser;
    if (!nz_parse_program(&parser, &prog.arena, src, &prog)) {
        fprintf(stderr, "%s\n", parser.error_msg);
        free(src);
        nz_arena_free(&prog.arena);
        return 1;
    }

    NzSema sema;
    if (!nz_sema_analyze(&sema, &prog)) {
        fprintf(stderr, "%s\n", sema.error_msg);
        free(src);
        nz_arena_free(&prog.arena);
        return 1;
    }

    NzCodegen cg;
    if (!nz_codegen_run(&cg, &prog, input_path)) {
        fprintf(stderr, "%s\n", cg.error_msg);
        free(src);
        nz_arena_free(&prog.arena);
        return 1;
    }

    if (!nz_codegen_emit_ir_file(&cg, ll_path)) {
        fprintf(stderr, "%s\n", cg.error_msg);
        free(src);
        nz_arena_free(&prog.arena);
        return 1;
    }

    if (bc_path && !nz_codegen_emit_bc_file(&cg, bc_path)) {
        fprintf(stderr, "%s\n", cg.error_msg);
        free(src);
        nz_arena_free(&prog.arena);
        return 1;
    }

    printf("Emitted LLVM IR to %s\n", ll_path);
    free(src);
    nz_arena_free(&prog.arena);
    return 0;
}
