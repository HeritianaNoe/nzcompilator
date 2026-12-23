/* ================================================================
 * New string methods: left / right / reverse / toChar
 * Add these functions to runtime/nz_runtime.c
 * (near the other nz_str_* functions)
 * ================================================================ */

#include <string.h>
#include <stdlib.h>
#include <stdint.h>

/* Assumes existing helpers: nz_str_dup, NzStrArray, nz_str_array_new, nz_str_array_push, nz_throw */

char* nz_str_left(const char* s, int64_t n) {
    if (!s) s = "";
    size_t len = strlen(s);
    if (n <= 0) return nz_str_dup("");
    if ((size_t)n >= len) return nz_str_dup(s);
    char* out = (char*)malloc((size_t)n + 1);
    if (!out) return NULL;
    memcpy(out, s, (size_t)n);
    out[n] = '\0';
    return out;
}

char* nz_str_right(const char* s, int64_t n) {
    if (!s) s = "";
    size_t len = strlen(s);
    if (n <= 0) return nz_str_dup("");
    if ((size_t)n >= len) return nz_str_dup(s);
    return nz_str_dup(s + (len - (size_t)n));
}

char* nz_str_reverse(const char* s) {
    if (!s) s = "";
    size_t len = strlen(s);
    char* out = (char*)malloc(len + 1);
    if (!out) return NULL;
    for (size_t i = 0; i < len; i++)
        out[i] = s[len - 1 - i];
    out[len] = '\0';
    return out;
}

/* Returns string[] — one element per byte/char (same model as existing byte-oriented APIs) */
NzStrArray* nz_str_to_char(const char* s) {
    if (!s) s = "";
    NzStrArray* a = nz_str_array_new();
    if (!a) return NULL;
    size_t len = strlen(s);
    for (size_t i = 0; i < len; i++) {
        char buf[2] = { s[i], '\0' };
        nz_str_array_push(a, buf);
    }
    return a;
}
