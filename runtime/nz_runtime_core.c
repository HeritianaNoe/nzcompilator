#include "nz_runtime.h"
#include <sys/types.h>
#include <sys/stat.h>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
/* Winsock2 before windows.h to avoid conflicts with the older winsock.h */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <wchar.h>
#include <direct.h>
#include <io.h>
#include <process.h>
#else
#include <pthread.h>
#include <time.h>
#include <errno.h>
#include <dirent.h>
#include <unistd.h>
#include <limits.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <signal.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <time.h>

#if defined(_MSC_VER)
#define NZ_TLS __declspec(thread)
#else
#define NZ_TLS _Thread_local
#endif

/* int, double and bool have no null value (there is no T? type): only strings, arrays and objects can be NULL */

#if defined(_MSC_VER) && !defined(strdup)
#define strdup _strdup
#endif

/* ================================================================
 * Memory management – reference counting + allocation monitoring
 * ================================================================ */
static long nz_alloc_count = 0;
static long nz_free_count  = 0;
static long nz_live_bytes  = 0;
static long nz_peak_bytes  = 0;

void* nz_alloc(size_t size) {
    void* p = calloc(1, size);
    if (p) {
        __sync_fetch_and_add(&nz_alloc_count, 1);
        __sync_fetch_and_add(&nz_live_bytes, (long)size);
        long live = nz_live_bytes;
        if (live > nz_peak_bytes) nz_peak_bytes = live;
    }
    return p;
}

void nz_free(void* p, size_t size) {
    if (!p) return;
    free(p);
    __sync_fetch_and_add(&nz_free_count, 1);
    __sync_fetch_and_sub(&nz_live_bytes, (long)size);
}

long nz_gc_alloc_count(void) { return nz_alloc_count; }
long nz_gc_free_count(void)  { return nz_free_count; }
long nz_gc_live_bytes(void)  { return nz_live_bytes; }
long nz_gc_peak_bytes(void)  { return nz_peak_bytes; }

void nz_gc_collect(void) {
    /* Future mark-sweep / generational. Refcount frees on zero today. */
}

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
    if (!a) nz_throw("NullPointerException: array is null");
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
    if (!a || index < 0 || index >= a->length) nz_throw("array index out of bounds");
    return a->data[index];
}

void nz_int_array_set(NzIntArray* a, int32_t index, int32_t value) {
    if (!a || index < 0 || index >= a->length) nz_throw("array index out of bounds");
    a->data[index] = value;
}

void nz_int_array_remove(NzIntArray* a, int32_t index) {
    if (!a || index < 0 || index >= a->length) nz_throw("array index out of bounds");
    for (int32_t i = index; i < a->length - 1; ++i) {
        a->data[i] = a->data[i + 1];
    }
    a->length--;
}
void nz_int_array_remove_value(NzIntArray* a, int32_t value) {
    if (!a) nz_throw("NullPointerException: array is null");
    for (int32_t i = 0; i < a->length; ++i) {
        if (a->data[i] == value) { nz_int_array_remove(a, i); return; }
    }
    nz_throw("array value not found");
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
    if (!a) nz_throw("NullPointerException: array is null");
    if (a->length >= a->capacity) {
        int32_t new_cap = a->capacity == 0 ? 4 : a->capacity * 2;
        char** nd = (char**)realloc(a->data, (size_t)new_cap * sizeof(char*));
        if (!nd) return;
        a->data = nd;
        a->capacity = new_cap;
    }
    a->data[a->length++] = value ? strdup(value) : NULL;
}

const char* nz_str_array_get(NzStrArray* a, int32_t index) {
    if (!a || index < 0 || index >= a->length) nz_throw("array index out of bounds");
    return a->data[index] ? nz_str_dup(a->data[index]) : NULL;
}

void nz_str_array_remove(NzStrArray* a, int32_t index) {
    if (!a || index < 0 || index >= a->length) nz_throw("array index out of bounds");
    free(a->data[index]);
    for (int32_t i = index; i < a->length - 1; ++i) {
        a->data[i] = a->data[i + 1];
    }
    a->data[a->length - 1] = NULL;
    a->length--;
}
void nz_str_array_remove_value(NzStrArray* a, const char* value) {
    if (!a) nz_throw("NullPointerException: array is null");
    for (int32_t i = 0; i < a->length; ++i) {
        if ((!a->data[i] && !value) || (a->data[i] && value && strcmp(a->data[i], value) == 0)) { nz_str_array_remove(a, i); return; }
    }
    nz_throw("array value not found");
}

void nz_str_array_set(NzStrArray* a, int32_t index, const char* value) {
    if (!a || index < 0 || index >= a->length) nz_throw("array index out of bounds");
    char* copy = value ? nz_str_dup(value) : NULL; /* dup first: value may be the old element */
    a->data[index] = copy;
}

bool nz_str_equals(const char* a, const char* b) {
    if (!a || !b) return a == b;
    return strcmp(a, b) == 0;
}

void nz_check_divisor(int32_t d) {
    if (d == 0) nz_throw("division by zero");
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
    if (!a) a = "null";
    if (!b) b = "null";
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
    snprintf(buf, sizeof(buf), "%.15g", v);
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
    fprintf(stdout, "%s\n", s ? s : "null");   /* one call: lines of different threads do not mix */
    fflush(stdout);
}

void nz_write_int(int32_t v) {
    printf("%d\n", v);
    fflush(stdout);
}

void nz_write_double(double v) {
    printf("%.15g\n", v);
    fflush(stdout);
}

void nz_write_bool(bool v) {
    puts(v ? "true" : "false");
    fflush(stdout);
}

void nz_write(const char* s) {
    nz_write_str(s);
}

/* Read one complete UTF-8 byte line from stdin. NULL means EOF before data. */
char* nz_read_line(void) {
    size_t length = 0, capacity = 128;
    char* line = (char*)malloc(capacity);
    if (!line) nz_throw("InputException: out of memory");
    int ch;
    while ((ch = getchar()) != EOF && ch != '\n') {
        if (length + 1 >= capacity) {
            if (capacity > SIZE_MAX / 2) {
                free(line);
                nz_throw("InputException: input line is too long");
            }
            capacity *= 2;
            char* grown = (char*)realloc(line, capacity);
            if (!grown) {
                free(line);
                nz_throw("InputException: out of memory");
            }
            line = grown;
        }
        line[length++] = (char)ch;
    }
    if (ch == EOF && length == 0) {
        free(line);
        return NULL;
    }
    if (length > 0 && line[length - 1] == '\r') --length;
    line[length] = '\0';
    return line;
}

/* ================================================================
 /* ================================================================
 * Exceptions – setjmp / longjmp stack
 *
 * Every exception carries a KIND (its class name: "Exception",
 * "DivisionByZeroException", ...) and a message. A catch clause with a type
 * only handles the kinds it matches (see nz_exception_matches); other kinds
 * keep travelling to the next enclosing try. The frame stack is made of
 * fixed-size chunks that are never moved (a jmp_buf must not be copied), so
 * the nesting depth is no longer limited to 64.
 * ================================================================ */
#include <setjmp.h>

#define NZ_TRY_CHUNK      64
#define NZ_TRY_MAX_CHUNKS 1024            /* 65536 nested try blocks per thread */

typedef struct {
    jmp_buf buf;
    char*   message;
    char*   kind;
} NzTryFrame;

static NZ_TLS NzTryFrame* nz_try_chunks[NZ_TRY_MAX_CHUNKS];   /* one stack per thread */
static NZ_TLS int         nz_try_sp = 0;

static NzTryFrame* nz_try_frame_at(int i) {
    int c = i / NZ_TRY_CHUNK;
    if (!nz_try_chunks[c]) {
        nz_try_chunks[c] = (NzTryFrame*)calloc(NZ_TRY_CHUNK, sizeof(NzTryFrame));
        if (!nz_try_chunks[c]) {
            fprintf(stderr, "nz: out of memory (try stack)\n");
            abort();
        }
    }
    return &nz_try_chunks[c][i % NZ_TRY_CHUNK];
}

/* setjmp() must be called by the function that owns the try block (the generated
 * code), never by a helper that returns: this only hands out the jmp_buf. */
void* nz_try_push(void) {
    if (nz_try_sp >= NZ_TRY_CHUNK * NZ_TRY_MAX_CHUNKS) {
        fprintf(stderr, "nz: try nesting limit exceeded (%d)\n", NZ_TRY_CHUNK * NZ_TRY_MAX_CHUNKS);
        abort();
    }
    NzTryFrame* f = nz_try_frame_at(nz_try_sp++);
    f->message = NULL;
    f->kind = NULL;
    return &f->buf;
}

/* The message / kind are not freed: the catch variable still points to them. */
void nz_try_end(void) {
    if (nz_try_sp > 0) --nz_try_sp;
}

/* Kind of a runtime-generated message: "XxxException: text" -> Xxx...Exception,
 * plus the historical unprefixed messages of the array / arithmetic runtime. */
static const char* nz_kind_of_message(const char* msg, char* buf, size_t cap) {
    if (!msg) return "Exception";
    const char* colon = strchr(msg, ':');
    if (colon && colon > msg && (size_t)(colon - msg) < cap) {
        size_t n = (size_t)(colon - msg);
        int ok = (n > 9 && strncmp(colon - 9, "Exception", 9) == 0);
        for (size_t i = 0; ok && i < n; ++i) {
            char ch = msg[i];
            if (!((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9'))) ok = 0;
        }
        if (ok) { memcpy(buf, msg, n); buf[n] = '\0'; return buf; }
    }
    if (strcmp(msg, "division by zero") == 0) return "DivisionByZeroException";
    if (strcmp(msg, "array index out of bounds") == 0) return "ArrayOutOfBoundsException";
    if (strcmp(msg, "array value not found") == 0) return "NoSuchElementException";
    return "Exception";
}

/* Throw an exception of the given kind (NULL or "" = deduced from the message). */
void nz_throw_kind(const char* kind, const char* msg) {
    char kbuf[96];
    if (!kind || !*kind) kind = nz_kind_of_message(msg, kbuf, sizeof(kbuf));
    if (nz_try_sp <= 0) {
        fprintf(stderr, "Uncaught exception: %s\n", msg ? msg : "(null)");
        exit(1);
    }
    NzTryFrame* f = nz_try_frame_at(nz_try_sp - 1);
    f->message = nz_str_dup(msg ? msg : "(null)");
    f->kind = nz_str_dup(kind);
#ifdef _WIN32
    longjmp(f->buf, 1);
#else
    _longjmp(f->buf, 1);
#endif
}

void nz_throw(const char* msg) {
    nz_throw_kind(NULL, msg);
}

const char* nz_caught_message(void) {
    if (nz_try_sp <= 0) return "";
    NzTryFrame* f = nz_try_frame_at(nz_try_sp - 1);
    return f->message ? f->message : "";
}

const char* nz_caught_kind(void) {
    if (nz_try_sp <= 0) return "Exception";
    NzTryFrame* f = nz_try_frame_at(nz_try_sp - 1);
    return f->kind ? f->kind : "Exception";
}

/* Does an exception of kind `kind` match `catch (catchKind e)`?
 * NULL, "", "string" and "Exception" catch everything. IOException is the parent of
 * FileException and InputException. */
bool nz_exception_matches(const char* kind, const char* catchKind) {
    if (!catchKind || !*catchKind) return true;
    if (strcmp(catchKind, "Exception") == 0 || strcmp(catchKind, "string") == 0) return true;
    if (!kind) kind = "Exception";
    if (strcmp(kind, catchKind) == 0) return true;
    if (strcmp(catchKind, "IOException") == 0 &&
        (strcmp(kind, "FileException") == 0 || strcmp(kind, "InputException") == 0)) return true;
    return false;
}

/* ================================================================
 /* ================================================================
 * Pseudo-random – Linear Congruential Generator
 * ================================================================ */
static uint32_t nz_rng_state = 1u;

void nz_rand_seed(int32_t seed) {
    if (seed == 0) seed = 1;
    nz_rng_state = (uint32_t)seed;
}

int32_t nz_rand(void) {
    /* Numerical Recipes LCG */
    nz_rng_state = nz_rng_state * 1664525u + 1013904223u;
    return (int32_t)(nz_rng_state >> 1); /* 0 .. 2^31-1 */
}

double nz_rand_double(void) {
    return (double)nz_rand() / 2147483647.0;
}

int32_t nz_rand_range(int32_t lo, int32_t hi) {
    if (hi < lo) {
        int32_t t = lo; lo = hi; hi = t;
    }
    if (lo == hi) return lo;
    int32_t span = hi - lo + 1;
    if (span <= 0) return lo;
    return lo + (nz_rand() % span);
}

 /* ================================================================
 * Object checks, 64-bit arrays
 * ================================================================ */
void nz_check_object(const void* p) { if (!p) nz_throw("NullPointerException: object is null"); }
char* nz_str_from_bool8(uint8_t v) { return nz_str_dup(v ? "true" : "false"); }
const char* nz_str_or_null(const char* s) { return s ? s : "null"; }

const char* nz_obj_to_string(void* obj, int32_t slot) {
    if (!obj) return "null";
    void** vtable = *(void***)obj;
    return ((const char* (*)(void*))vtable[slot])(obj);
}

/* Same layout as NzIntArray (length / isEmpty work on every array), 64-bit slots. */
typedef struct { NzObject header; int64_t* data; int32_t length; int32_t capacity; } NzWideArray;

void* nz_wide_array_new(void) {
    NzWideArray* a = (NzWideArray*)calloc(1, sizeof(NzWideArray));
    if (a) a->header.refcount = 1;
    return a;
}

void nz_wide_array_push(void* p, int64_t v) {
    NzWideArray* a = (NzWideArray*)p;
    if (!a) nz_throw("NullPointerException: array is null");
    if (a->length >= a->capacity) {
        int32_t cap = a->capacity ? a->capacity * 2 : 4;
        int64_t* d = (int64_t*)realloc(a->data, (size_t)cap * sizeof(int64_t));
        if (!d) nz_throw("out of memory");
        a->data = d;
        a->capacity = cap;
    }
    a->data[a->length++] = v;
}

static NzWideArray* nz_wide_at(void* p, int32_t i) {
    NzWideArray* a = (NzWideArray*)p;
    if (!a || i < 0 || i >= a->length) nz_throw("array index out of bounds");
    return a;
}
int64_t nz_wide_array_get(void* p, int32_t i) { return nz_wide_at(p, i)->data[i]; }
void nz_wide_array_set(void* p, int32_t i, int64_t v) { nz_wide_at(p, i)->data[i] = v; }
void nz_wide_array_remove(void* p, int32_t i) {
    NzWideArray* a = nz_wide_at(p, i);
    memmove(a->data + i, a->data + i + 1, (size_t)(a->length - i - 1) * sizeof(int64_t));
    a->length--;
}
void nz_wide_array_remove_value(void* p, int64_t value) {
    NzWideArray* a = (NzWideArray*)p;
    if (!a) nz_throw("NullPointerException: array is null");
    for (int32_t i = 0; i < a->length; ++i) {
        if (a->data[i] == value) { nz_wide_array_remove(p, i); return; }
    }
    nz_throw("array value not found");
}

