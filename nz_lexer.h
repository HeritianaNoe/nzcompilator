#ifndef NZ_LEXER_H
#define NZ_LEXER_H

#include <stddef.h>
#include <stdbool.h>

typedef enum {
    TOK_EOF = 0,
    TOK_IDENT,
    TOK_INT_LIT,
    TOK_FLOAT_LIT,
    TOK_STRING_LIT,
    TOK_SINGLE_STR,

    /* Keywords */
    TOK_VOID,
    TOK_INT,
    TOK_BOOL,
    TOK_DOUBLE,
    TOK_STRING,
    TOK_CONST,
    TOK_NULL,
    TOK_TRUE,
    TOK_FALSE,
    TOK_CLASS,
    TOK_INTERFACE,
    TOK_STRUCT,
    TOK_EXTENDS,
    TOK_IMPLEMENTS,
    TOK_OVERRIDE,
    TOK_THIS,
    TOK_RETURN,
    TOK_FOR,
    TOK_WHILE,
    TOK_DO,
    TOK_IF,
    TOK_ELSE,
    TOK_SELECT,
    TOK_CASE,
    TOK_DEFAULT,
    TOK_BREAK,

    /* Punctuation & Operators */
    TOK_LPAREN,
    TOK_RPAREN,
    TOK_LBRACE,
    TOK_RBRACE,
    TOK_LBRACKET,
    TOK_RBRACKET,
    TOK_SEMI,
    TOK_COLON,
    TOK_COMMA,
    TOK_DOT,
    TOK_QUESTION,
    TOK_ARROW,        /* => */

    TOK_PLUS,
    TOK_PLUS_EQ,
    TOK_INC,          /* ++ */
    TOK_MINUS,
    TOK_MINUS_EQ,
    TOK_DEC,          /* -- */
    TOK_STAR,
    TOK_STAR_EQ,
    TOK_SLASH,
    TOK_SLASH_EQ,

    TOK_PIPE,         /* | */
    TOK_AMP,          /* & */
    TOK_CARET,        /* ^ */
    TOK_TILDE,        /* ~ */
    TOK_SHL,          /* << */
    TOK_SHR,          /* >> */

    TOK_OR,           /* || */
    TOK_AND,          /* && */
    TOK_BANG,         /* ! */
    TOK_EQ,           /* = */
    TOK_EQEQ,         /* == */
    TOK_NEQ,          /* != */
    TOK_LT,           /* < */
    TOK_LTE,          /* <= */
    TOK_GT,           /* > */
    TOK_GTE,          /* >= */

    TOK_ERROR
} NzTokenKind;

typedef struct {
    NzTokenKind kind;
    const char *start;
    size_t length;
    int line;
    int col;
    long long int_val;
    double float_val;
} NzToken;

typedef struct {
    const char *src;
    size_t len;
    size_t pos;
    int line;
    int col;
} NzLexer;

void nz_lexer_init(NzLexer *lexer, const char *src);
NzToken nz_lexer_next(NzLexer *lexer);
const char *nz_token_kind_name(NzTokenKind kind);

#endif /* NZ_LEXER_H */