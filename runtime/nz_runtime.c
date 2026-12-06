#include "nz_runtime.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_MSC_VER) && !defined(strdup)
#define strdup _strdup
#endif

void nz_retain(NzObject* obj) {
    if (obj) obj->refcount++;
}

void nz_release(NzObject* obj) {
    if (!obj) return;
    if (--obj->refcount <= 0) {
        if (obj->destroy) obj->destroy(obj);
        else free(obj);
    }
}

static void nz_int_array_destroy(NzObject* obj) {
    NzIntArray* a = (NzIntArray*)obj;
    free(a->data);
    free(a);
}

NzIntArray* nz_int_array_new(void) {
    NzIntArray* a = (NzIntArray*)calloc(1, sizeof(NzIntArray));
    if (!a) return NULL;
    a->header.refcount = 1;
    a->header.destroy = nz_int_array_destroy;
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
    nz_release((NzObject*)a);
}

static void nz_str_array_destroy(NzObject* obj) {
    NzStrArray* a = (NzStrArray*)obj;
    if (a->data) {
        for (int32_t i = 0; i < a->length; i++) free(a->data[i]);
        free(a->data);
    }
    free(a);
}

NzStrArray* nz_str_array_new(void) {
    NzStrArray* a = (NzStrArray*)calloc(1, sizeof(NzStrArray));
    if (!a) return NULL;
    a->header.refcount = 1;
    a->header.destroy = nz_str_array_destroy;
    return a;
}

void nz_str_array_push(NzStrArray* a, const char* value) {
    if (!a) return;
    if (a->length >= a->capacity) {
        int32_t new_cap = a->capacity == 0 ? 4 : a->capacity * 2;
        char** nd = (char**)realloc(a->data, (size_t)new_cap * sizeof(char*));
        if (!nd) return;
        a->data = nd;
        a->capacity = new_cap;
    }
    a->data[a->length++] = value ? strdup(value) : strdup("");
}

const char* nz_str_array_get(NzStrArray* a, int32_t index) {
    if (!a || index < 0 || index >= a->length) return "";
    return a->data[index] ? a->data[index] : "";
}

int32_t nz_str_array_length(NzStrArray* a) {
    return a ? a->length : 0;
}

bool nz_str_array_is_empty(NzStrArray* a) {
    return !a || a->length == 0;
}

char* nz_str_dup(const char* s) {
    if (!s) s = "";
    size_t n = strlen(s);
    char* r = (char*)malloc(n + 1);
    if (r) memcpy(r, s, n + 1);
    return r;
}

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
    return nz_str_dup(buf);
}

char* nz_str_from_double(double v) {
    char buf[64];
    snprintf(buf, sizeof(buf), "%g", v);
    return nz_str_dup(buf);
}

char* nz_str_from_bool(bool v) {
    return nz_str_dup(v ? "true" : "false");
}

char* nz_str_interpolate(const char** parts) {
    if (!parts) return nz_str_dup("");
    size_t total = 0;
    for (const char** p = parts; *p; ++p) total += strlen(*p);
    char* r = (char*)malloc(total + 1);
    if (!r) return NULL;
    char* out = r;
    for (const char** p = parts; *p; ++p) {
        size_t n = strlen(*p);
        memcpy(out, *p, n);
        out += n;
    }
    *out = '\0';
    return r;
}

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
