#include "nz_runtime.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------- int[] ---------- */

NzIntArray* nz_int_array_new(void) {
    NzIntArray* a = (NzIntArray*)malloc(sizeof(NzIntArray));
    if (!a) return NULL;
    a->data = NULL;
    a->length = 0;
    a->capacity = 0;
    return a;
}

void nz_int_array_push(NzIntArray* a, int32_t value) {
    if (!a) return;
    if (a->length >= a->capacity) {
        int32_t new_cap = a->capacity == 0 ? 4 : a->capacity * 2;
        int32_t* nd = (int32_t*)realloc(a->data, (size_t)new_cap * sizeof(int32_t));
        if (!nd) return;
        a->data = nd;
        a->capacity = new_cap;
    }
    a->data[a->length++] = value;
}

int32_t nz_int_array_get(NzIntArray* a, int32_t index) {
    if (!a || index < 0 || index >= a->length) return 0;
    return a->data[index];
}

void nz_int_array_set(NzIntArray* a, int32_t index, int32_t value) {
    if (!a || index < 0 || index >= a->length) return;
    a->data[index] = value;
}

int32_t nz_int_array_length(NzIntArray* a) {
    return a ? a->length : 0;
}

bool nz_int_array_is_empty(NzIntArray* a) {
    return !a || a->length == 0;
}

void nz_int_array_free(NzIntArray* a) {
    if (!a) return;
    free(a->data);
    free(a);
}

/* ---------- strings ---------- */

char* nz_str_concat(const char* a, const char* b) {
    if (!a) a = "";
    if (!b) b = "";
    size_t la = strlen(a), lb = strlen(b);
    char* r = (char*)malloc(la + lb + 1);
    if (!r) return NULL;
    memcpy(r, a, la);
    memcpy(r + la, b, lb);
    r[la + lb] = '\0';
    return r;
}

char* nz_str_from_int(int32_t v) {
    char buf[32];
    snprintf(buf, sizeof(buf), "%d", v);
    char* r = (char*)malloc(strlen(buf) + 1);
    if (r) strcpy(r, buf);
    return r;
}

char* nz_str_from_double(double v) {
    char buf[64];
    snprintf(buf, sizeof(buf), "%g", v);
    char* r = (char*)malloc(strlen(buf) + 1);
    if (r) strcpy(r, buf);
    return r;
}

char* nz_str_from_bool(bool v) {
    const char* s = v ? "true" : "false";
    char* r = (char*)malloc(strlen(s) + 1);
    if (r) strcpy(r, s);
    return r;
}

/* ---------- write ---------- */

void nz_write_str(const char* s) {
    if (s) fputs(s, stdout);
    fputc('\n', stdout);
    fflush(stdout);
}

void nz_write_int(int32_t v) {
    printf("%d\n", v);
    fflush(stdout);
}

void nz_write_double(double v) {
    printf("%g\n", v);
    fflush(stdout);
}

void nz_write_bool(bool v) {
    puts(v ? "true" : "false");
    fflush(stdout);
}

void nz_write(const char* s) {
    nz_write_str(s);
}
