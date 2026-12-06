#include "nz_lexer.h"
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <stdio.h>

void nz_lexer_init(NzLexer *lexer, const char *src) {
    lexer->src = src;
    lexer->len = strlen(src);
    lexer->pos = 0;
    lexer->line = 1;
    lexer->col = 1;
}

static char peek_at(NzLexer *l, size_t offset) {
    if (l->pos + offset >= l->len) return '\0';
    return l->src[l->pos + offset];
}

static char advance_char(NzLexer *l) {
    if (l->pos >= l->len) return '\0';
    char c = l->src[l->pos++];
    if (c == '\n') {
        l->line++;
        l->col = 1;
    } else {
        l->col++;
    }
    return c;
}

static void skip_ws_and_comments(NzLexer *l) {
    for (;;) {
        char c = peek_at(l, 0);
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            advance_char(l);
        } else if (c == '/' && peek_at(l, 1) == '/') {
            while (peek_at(l, 0) != '\0' && peek_at(l, 0) != '\n') {
                advance_char(l);
            }
        } else if (c == '/' && peek_at(l, 1) == '*') {
            advance_char(l);
            advance_char(l);
            while (peek_at(l, 0) != '\0') {
                if (peek_at(l, 0) == '*' && peek_at(l, 1) == '/') {
                    advance_char(l);
                    advance_char(l);
                    break;
                }
                advance_char(l);
            }
        } else {
            break;
        }
    }
}

static NzToken make_tok(NzTokenKind kind, const char *start, size_t length, int line, int col) {
    NzToken t;
    memset(&t, 0, sizeof(t));
    t.kind = kind;
    t.start = start;
    t.length = length;
    t.line = line;
    t.col = col;
    return t;
}

static NzTokenKind keyword_lookup(const char *s, size_t len) {
    struct Kw { const char *kw; NzTokenKind kind; };
    static const struct Kw kws[] = {
        {"void", TOK_VOID}, {"int", TOK_INT}, {"bool", TOK_BOOL},
        {"double", TOK_DOUBLE}, {"string", TOK_STRING}, {"const", TOK_CONST},
        {"null", TOK_NULL}, {"true", TOK_TRUE}, {"false", TOK_FALSE},
        {"class", TOK_CLASS}, {"interface", TOK_INTERFACE}, {"struct", TOK_STRUCT},
        {"extends", TOK_EXTENDS}, {"implements", TOK_IMPLEMENTS},
        {"override", TOK_OVERRIDE}, {"this", TOK_THIS}, {"return", TOK_RETURN},
        {"for", TOK_FOR}, {"while", TOK_WHILE}, {"do", TOK_DO},
        {"if", TOK_IF}, {"else", TOK_ELSE}, {"select", TOK_SELECT},
        {"case", TOK_CASE}, {"default", TOK_DEFAULT}, {"break", TOK_BREAK}
    };
    for (size_t i = 0; i < sizeof(kws) / sizeof(kws[0]); i++) {
        if (strlen(kws[i].kw) == len && memcmp(kws[i].kw, s, len) == 0) {
            return kws[i].kind;
        }
    }
    return TOK_IDENT;
}

NzToken nz_lexer_next(NzLexer *l) {
    skip_ws_and_comments(l);
    int line = l->line;
    int col = l->col;
    const char *start = l->src + l->pos;

    if (l->pos >= l->len) {
        return make_tok(TOK_EOF, start, 0, line, col);
    }

    char c = advance_char(l);

    if (isalpha((unsigned char)c) || c == '_') {
        while (isalnum((unsigned char)peek_at(l, 0)) || peek_at(l, 0) == '_') {
            advance_char(l);
        }
        size_t len = (size_t)((l->src + l->pos) - start);
        return make_tok(keyword_lookup(start, len), start, len, line, col);
    }

    if (isdigit((unsigned char)c)) {
        bool is_float = false;
        while (isdigit((unsigned char)peek_at(l, 0))) {
            advance_char(l);
        }
        if (peek_at(l, 0) == '.' && isdigit((unsigned char)peek_at(l, 1))) {
            is_float = true;
            advance_char(l);
            while (isdigit((unsigned char)peek_at(l, 0))) {
                advance_char(l);
            }
        }
        size_t len = (size_t)((l->src + l->pos) - start);
        char *buf = (char *)malloc(len + 1);
        memcpy(buf, start, len);
        buf[len] = '\0';
        NzToken tok = make_tok(is_float ? TOK_FLOAT_LIT : TOK_INT_LIT, start, len, line, col);
        if (is_float) tok.float_val = strtod(buf, NULL);
        else tok.int_val = strtoll(buf, NULL, 10);
        free(buf);
        return tok;
    }

    if (c == '"' || c == '\'') {
        char quote = c;
        const char *inner_start = l->src + l->pos;
        while (peek_at(l, 0) != '\0' && peek_at(l, 0) != quote) {
            if (peek_at(l, 0) == '\\' && peek_at(l, 1) != '\0') {
                advance_char(l);
            }
            advance_char(l);
        }
        size_t inner_len = (size_t)((l->src + l->pos) - inner_start);
        if (peek_at(l, 0) == quote) {
            advance_char(l);
        } else {
            return make_tok(TOK_ERROR, start, (size_t)((l->src + l->pos) - start), line, col);
        }
        NzTokenKind k = (quote == '"') ? TOK_STRING_LIT : TOK_SINGLE_STR;
        return make_tok(k, inner_start, inner_len, line, col);
    }

    switch (c) {
        case '(': return make_tok(TOK_LPAREN, start, 1, line, col);
        case ')': return make_tok(TOK_RPAREN, start, 1, line, col);
        case '{': return make_tok(TOK_LBRACE, start, 1, line, col);
        case '}': return make_tok(TOK_RBRACE, start, 1, line, col);
        case '[': return make_tok(TOK_LBRACKET, start, 1, line, col);
        case ']': return make_tok(TOK_RBRACKET, start, 1, line, col);
        case ';': return make_tok(TOK_SEMI, start, 1, line, col);
        case ':': return make_tok(TOK_COLON, start, 1, line, col);
        case ',': return make_tok(TOK_COMMA, start, 1, line, col);
        case '.': return make_tok(TOK_DOT, start, 1, line, col);
        case '?': return make_tok(TOK_QUESTION, start, 1, line, col);
        case '~': return make_tok(TOK_TILDE, start, 1, line, col);
        case '^': return make_tok(TOK_CARET, start, 1, line, col);
        case '=':
            if (peek_at(l, 0) == '=') { advance_char(l); return make_tok(TOK_EQEQ, start, 2, line, col); }
            if (peek_at(l, 0) == '>') { advance_char(l); return make_tok(TOK_ARROW, start, 2, line, col); }
            return make_tok(TOK_EQ, start, 1, line, col);
        case '+':
            if (peek_at(l, 0) == '+') { advance_char(l); return make_tok(TOK_INC, start, 2, line, col); }
            if (peek_at(l, 0) == '=') { advance_char(l); return make_tok(TOK_PLUS_EQ, start, 2, line, col); }
            return make_tok(TOK_PLUS, start, 1, line, col);
        case '-':
            if (peek_at(l, 0) == '-') { advance_char(l); return make_tok(TOK_DEC, start, 2, line, col); }
            if (peek_at(l, 0) == '=') { advance_char(l); return make_tok(TOK_MINUS_EQ, start, 2, line, col); }
            return make_tok(TOK_MINUS, start, 1, line, col);
        case '*':
            if (peek_at(l, 0) == '=') { advance_char(l); return make_tok(TOK_STAR_EQ, start, 2, line, col); }
            return make_tok(TOK_STAR, start, 1, line, col);
        case '/':
            if (peek_at(l, 0) == '=') { advance_char(l); return make_tok(TOK_SLASH_EQ, start, 2, line, col); }
            return make_tok(TOK_SLASH, start, 1, line, col);
        case '|':
            if (peek_at(l, 0) == '|') { advance_char(l); return make_tok(TOK_OR, start, 2, line, col); }
            return make_tok(TOK_PIPE, start, 1, line, col);
        case '&':
            if (peek_at(l, 0) == '&') { advance_char(l); return make_tok(TOK_AND, start, 2, line, col); }
            return make_tok(TOK_AMP, start, 1, line, col);
        case '!':
            if (peek_at(l, 0) == '=') { advance_char(l); return make_tok(TOK_NEQ, start, 2, line, col); }
            return make_tok(TOK_BANG, start, 1, line, col);
        case '<':
            if (peek_at(l, 0) == '<') { advance_char(l); return make_tok(TOK_SHL, start, 2, line, col); }
            if (peek_at(l, 0) == '=') { advance_char(l); return make_tok(TOK_LTE, start, 2, line, col); }
            return make_tok(TOK_LT, start, 1, line, col);
        case '>':
            if (peek_at(l, 0) == '>') { advance_char(l); return make_tok(TOK_SHR, start, 2, line, col); }
            if (peek_at(l, 0) == '=') { advance_char(l); return make_tok(TOK_GTE, start, 2, line, col); }
            return make_tok(TOK_GT, start, 1, line, col);
        default:
            return make_tok(TOK_ERROR, start, 1, line, col);
    }
}

const char *nz_token_kind_name(NzTokenKind kind) {
    switch (kind) {
        case TOK_EOF: return "EOF";
        case TOK_IDENT: return "IDENT";
        case TOK_INT_LIT: return "INT_LIT";
        case TOK_FLOAT_LIT: return "FLOAT_LIT";
        case TOK_STRING_LIT: return "STRING_LIT";
        case TOK_SINGLE_STR: return "SINGLE_STR";
        case TOK_ARROW: return "=>";
        default: return "TOKEN";
    }
}