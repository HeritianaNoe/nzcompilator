#ifndef NZ_PARSER_H
#define NZ_PARSER_H

#include <stdbool.h>
#include "nz_lexer.h"
#include "nz_ast.h"

typedef struct {
    NzLexer lexer;
    NzToken current;
    NzToken previous;
    NzArena *arena;
    bool had_error;
    char error_msg[512];
} NzParser;

bool nz_parse_program(NzParser *parser, NzArena *arena, const char *src, NzProgram *out_prog);

#endif /* NZ_PARSER_H */