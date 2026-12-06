#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

typedef struct {
    void **items;
    size_t len;
    size_t cap;
} NzArray;

typedef struct {
    char *key;
    void *val;
} NzMapEntry;

typedef struct {
    NzMapEntry *entries;
    size_t count;
    size_t cap;
} NzMap;

void nz_guard_non_null(void *ptr) {
    if (!ptr) {
        fprintf(stderr, "Runtime error: null reference dereference in .nz program\n");
        exit(1);
    }
}

void *nz_alloc_obj(size_t bytes) {
    void *p = calloc(1, bytes > 0 ? bytes : 16);
    if (!p) exit(1);
    return p;
}

void *nz_box_int(int64_t v) {
    int64_t *p = (int64_t *)malloc(sizeof(int64_t));
    *p = v;
    return p;
}

int64_t nz_unbox_int(void *p) {
    if (!p) return 0;
    return *(int64_t *)p;
}

int64_t nz_str_len(const char *s) {
    return s ? (int64_t)strlen(s) : 0;
}

char *nz_str_concat(const char *a, const char *b) {
    const char *sa = a ? a : "";
    const char *sb = b ? b : "";
    size_t la = strlen(sa), lb = strlen(sb);
    char *out = (char *)malloc(la + lb + 1);
    memcpy(out, sa, la);
    memcpy(out + la, sb, lb);
    out[la + lb] = '\0';
    return out;
}

char *nz_int_to_str(int64_t v) {
    char buf[32];
    snprintf(buf, sizeof(buf), "%lld", (long long)v);
    return strdup(buf);
}

char *nz_double_to_str(double v) {
    char buf[64];
    snprintf(buf, sizeof(buf), "%g", v);
    return strdup(buf);
}

void *nz_arr_new(int64_t initial_cap) {
    NzArray *a = (NzArray *)malloc(sizeof(NzArray));
    a->cap = initial_cap > 4 ? (size_t)initial_cap : 8;
    a->len = 0;
    a->items = (void **)calloc(a->cap, sizeof(void *));
    return a;
}

void nz_arr_push(void *arr_ptr, void *val) {
    NzArray *a = (NzArray *)arr_ptr;
    if (!a) return;
    if (a->len >= a->cap) {
        a->cap *= 2;
        a->items = (void **)realloc(a->items, sizeof(void *) * a->cap);
    }
    a->items[a->len++] = val;
}

void *nz_arr_pop(void *arr_ptr) {
    NzArray *a = (NzArray *)arr_ptr;
    if (!a || a->len == 0) return NULL;
    return a->items[--a->len];
}

int64_t nz_arr_len(void *arr_ptr) {
    NzArray *a = (NzArray *)arr_ptr;
    return a ? (int64_t)a->len : 0;
}

void *nz_arr_get(void *arr_ptr, int64_t idx) {
    NzArray *a = (NzArray *)arr_ptr;
    if (!a || idx < 0 || (size_t)idx >= a->len) return NULL;
    return a->items[(size_t)idx];
}

void **nz_arr_at_ptr(void *arr_ptr, int64_t idx) {
    NzArray *a = (NzArray *)arr_ptr;
    if (!a || idx < 0) return NULL;
    while ((size_t)idx >= a->len) {
        nz_arr_push(a, NULL);
    }
    return &a->items[(size_t)idx];
}

void *nz_map_new(void) {
    NzMap *m = (NzMap *)calloc(1, sizeof(NzMap));
    m->cap = 8;
    m->entries = (NzMapEntry *)calloc(m->cap, sizeof(NzMapEntry));
    return m;
}

static NzMapEntry *find_entry(NzMap *m, const char *key) {
    const char *k = key ? key : "";
    for (size_t i = 0; i < m->count; i++) {
        if (strcmp(m->entries[i].key, k) == 0) return &m->entries[i];
    }
    return NULL;
}

static NzMapEntry *find_or_create_entry(NzMap *m, const char *key) {
    NzMapEntry *e = find_entry(m, key);
    if (e) return e;
    const char *k = key ? key : "";
    if (m->count >= m->cap) {
        m->cap *= 2;
        m->entries = (NzMapEntry *)realloc(m->entries, sizeof(NzMapEntry) * m->cap);
        if (!m->entries) return NULL;
    }
    e = &m->entries[m->count++];
    e->key = strdup(k);
    e->val = NULL;
    return e;
}

void nz_map_set(void *map_ptr, const char *key, void *val) {
    NzMap *m = (NzMap *)map_ptr;
    if (!m) return;
    NzMapEntry *e = find_or_create_entry(m, key);
    if (e) e->val = val;
}

void *nz_map_get(void *map_ptr, const char *key) {
    NzMap *m = (NzMap *)map_ptr;
    if (!m) return NULL;
    NzMapEntry *e = find_entry(m, key);
    return e ? e->val : NULL;
}

void **nz_map_get_ptr(void *map_ptr, const char *key) {
    NzMap *m = (NzMap *)map_ptr;
    if (!m) return NULL;
    NzMapEntry *e = find_or_create_entry(m, key);
    return e ? &e->val : NULL;
}

void nz_write_int(int64_t v)    { printf("%lld\n", (long long)v); }
void nz_write_str(const char *s) { printf("%s\n", s ? s : "null"); }
void nz_write_double(double v)   { printf("%g\n", v); }
void nz_write_bool(bool v)     { printf("%s\n", v ? "true" : "false"); }