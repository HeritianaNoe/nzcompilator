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
#include <sys/time.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <poll.h>
#endif
#include <inttypes.h>
#include <stddef.h>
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

/* NZ_GC (the runtime linked into NZ programs): every allocation goes through the Boehm collector.
 * Without it (unit tests, sanitizers) the C allocator is used.
 * NZ_CALLOC_ROOT is for memory only reachable from thread-local variables, which the collector may not scan.
 *
 * Memory model: in NZ programs the Boehm collector TRACES and reclaims unreachable objects.
 * The code generator never calls nz_retain / nz_release (they are only used by the unit tests),
 * so do not replace GC_MALLOC with an allocator that the collector does not scan.
 */
#ifdef NZ_GC
#  include <gc.h>
#  undef strdup
#  define malloc(n)            GC_MALLOC(n)
#  define calloc(n, m)         GC_MALLOC((size_t)(n) * (size_t)(m))
#  define realloc(p, n)        GC_REALLOC((p), (n))
#  define free(p)              GC_FREE(p)
#  define strdup(s)            GC_STRDUP(s)
#  define NZ_CALLOC_ROOT(n, m) GC_MALLOC_UNCOLLECTABLE((size_t)(n) * (size_t)(m))
static char* nz_rooted(char* s) {   /* move a string that only a thread-local will point to */
    if (!s) return s;
    char* r = (char*)GC_MALLOC_UNCOLLECTABLE(strlen(s) + 1);
    if (r) strcpy(r, s);
    return r;
}
#else
#  define NZ_CALLOC_ROOT(n, m) calloc((n), (m))
#  define nz_rooted(s)         (s)
#endif

#if defined(_MSC_VER) && !defined(strdup)
#define strdup _strdup
#endif

/* Internal invariant checks. Always on: a broken refcount or capacity is a compiler/runtime bug. */
#define NZ_ASSERT(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "nz: internal assertion failed: %s (%s:%d)\n", (msg), __FILE__, __LINE__); \
        abort(); \
    } \
} while (0)

/* ================================================================
 * Memory management - atomic reference counting + allocation monitoring
 *
 * Every NzObject (arrays, ...) carries a reference count. retain / release are
 * lock-free and safe to call from several threads: the object is destroyed by
 * exactly one thread, the one whose release brings the count from 1 to 0.
 * Releasing an object that is already dead (count <= 0) is a bug of the caller:
 * it is reported and the process aborts instead of corrupting the heap.
 *
 * nz_alloc / nz_free are the counted allocator used for runtime object headers;
 * nz_gc_* report those allocations (element buffers are not counted).
 * ================================================================ */
#if defined(_MSC_VER)
#include <intrin.h>
static int32_t nz_atomic_add32(volatile int32_t* p, int32_t v) { return (int32_t)_InterlockedExchangeAdd((volatile long*)p, (long)v); }
static int32_t nz_atomic_load32(volatile int32_t* p) { return (int32_t)_InterlockedOr((volatile long*)p, 0); }
static int     nz_atomic_cas32(volatile int32_t* p, int32_t expected, int32_t desired) {
    return _InterlockedCompareExchange((volatile long*)p, (long)desired, (long)expected) == (long)expected;
}
static int64_t nz_atomic_add64(volatile int64_t* p, int64_t v) { return (int64_t)_InterlockedExchangeAdd64((volatile __int64*)p, (__int64)v); }
static int64_t nz_atomic_load64(volatile int64_t* p) { return (int64_t)_InterlockedOr64((volatile __int64*)p, 0); }
static int     nz_atomic_cas64(volatile int64_t* p, int64_t expected, int64_t desired) {
    return _InterlockedCompareExchange64((volatile __int64*)p, (__int64)desired, (__int64)expected) == (__int64)expected;
}
#else
static int32_t nz_atomic_add32(volatile int32_t* p, int32_t v) { return __atomic_fetch_add(p, v, __ATOMIC_ACQ_REL); }
static int32_t nz_atomic_load32(volatile int32_t* p) { return __atomic_load_n(p, __ATOMIC_ACQUIRE); }
static int     nz_atomic_cas32(volatile int32_t* p, int32_t expected, int32_t desired) {
    return __atomic_compare_exchange_n(p, &expected, desired, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}
static int64_t nz_atomic_add64(volatile int64_t* p, int64_t v) { return __atomic_fetch_add(p, v, __ATOMIC_ACQ_REL); }
static int64_t nz_atomic_load64(volatile int64_t* p) { return __atomic_load_n(p, __ATOMIC_ACQUIRE); }
static int     nz_atomic_cas64(volatile int64_t* p, int64_t expected, int64_t desired) {
    return __atomic_compare_exchange_n(p, &expected, desired, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}
#endif

static volatile int64_t nz_alloc_count = 0;
static volatile int64_t nz_free_count  = 0;
static volatile int64_t nz_live_bytes  = 0;
static volatile int64_t nz_peak_bytes  = 0;

void* nz_alloc(size_t size) {
    void* p = calloc(1, size ? size : 1);
    if (!p) return NULL;
    nz_atomic_add64(&nz_alloc_count, 1);
    int64_t live = nz_atomic_add64(&nz_live_bytes, (int64_t)size) + (int64_t)size;
    int64_t peak = nz_atomic_load64(&nz_peak_bytes);
    while (live > peak && !nz_atomic_cas64(&nz_peak_bytes, peak, live)) peak = nz_atomic_load64(&nz_peak_bytes);
    return p;
}

void nz_free(void* p, size_t size) {
    if (!p) return;
    free(p);
    nz_atomic_add64(&nz_free_count, 1);
    nz_atomic_add64(&nz_live_bytes, -(int64_t)size);
}

long nz_gc_alloc_count(void) { return (long)nz_atomic_load64(&nz_alloc_count); }
long nz_gc_free_count(void)  { return (long)nz_atomic_load64(&nz_free_count); }
long nz_gc_live_bytes(void)  { return (long)nz_atomic_load64(&nz_live_bytes); }
long nz_gc_peak_bytes(void)  { return (long)nz_atomic_load64(&nz_peak_bytes); }
void nz_gc_collect(void)     { /* reference counting frees objects as soon as the last reference is released */ }

static void nz_refcount_fatal(const char* what) {
    fprintf(stderr, "nz: fatal: %s (reference count underflow)\n", what);
    abort();
}

void nz_retain(NzObject* obj) {
    if (!obj) return;
    if (nz_atomic_add32(&obj->refcount, 1) <= 0) nz_refcount_fatal("retain of a released object");
}

void nz_release(NzObject* obj) {
    if (!obj) return;
    int32_t prev = nz_atomic_add32(&obj->refcount, -1);
    if (prev == 1) {
        if (obj->destroy) obj->destroy(obj);
        else free(obj);
    } else if (prev <= 0) {
        nz_refcount_fatal("release of an already released object");
    }
}

static void nz_int_array_destroy(NzObject* obj) {
    NzIntArray* a = (NzIntArray*)obj;
    free(a->data);
    nz_free(a, sizeof(NzIntArray));
}

NzIntArray* nz_int_array_new(void) {
    NzIntArray* a = (NzIntArray*)nz_alloc(sizeof(NzIntArray));
    if (!a) return NULL;
    a->header.refcount = 1;
    a->header.destroy = nz_int_array_destroy;
    return a;
}

void nz_int_array_push(NzIntArray* a, int64_t value) {
    if (!a) nz_throw_kind("NullPointerException", "array is null");
    if (a->length >= a->capacity) {
        if (a->capacity > INT64_MAX / 2 || a->capacity < 0) {
            nz_throw_kind("OutOfMemoryException", "integer array capacity overflow");
        }
        int64_t new_cap = a->capacity == 0 ? 4 : a->capacity * 2;
        if ((size_t)new_cap > SIZE_MAX / sizeof(int64_t)) {
            nz_throw_kind("OutOfMemoryException", "integer array too large");
        }
        int64_t* nd = (int64_t*)realloc(a->data, (size_t)new_cap * sizeof(int64_t));
        if (!nd) nz_throw_kind("OutOfMemoryException", "out of memory");
        a->data = nd;
        a->capacity = new_cap;
    }
    a->data[a->length++] = value;
}

int64_t nz_int_array_get(NzIntArray* a, int64_t index) {
    if (!a || index < 0 || index >= a->length)
        nz_throw_kind("ArrayOutOfBoundsException", "array index out of bounds");
    return a->data[index];
}

void nz_int_array_set(NzIntArray* a, int64_t index, int64_t value) {
    if (!a || index < 0 || index >= a->length)
        nz_throw_kind("ArrayOutOfBoundsException", "array index out of bounds");
    a->data[index] = value;
}

void nz_int_array_remove(NzIntArray* a, int64_t index) {
    if (!a || index < 0 || index >= a->length)
        nz_throw_kind("ArrayOutOfBoundsException", "array index out of bounds");
    for (int32_t i = index; i < a->length - 1; ++i) {
        a->data[i] = a->data[i + 1];
    }
    a->length--;
}
void nz_int_array_remove_value(NzIntArray* a, int64_t value) {
    if (!a) nz_throw_kind("NullPointerException", "array is null");
    for (int32_t i = 0; i < a->length; ++i) {
        if (a->data[i] == value) { nz_int_array_remove(a, i); return; }
    }
    nz_throw_kind("NoSuchElementException", "array value not found");
}

int64_t nz_int_array_length(NzIntArray* a) {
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
    nz_free(a, sizeof(NzStrArray));
}

NzStrArray* nz_str_array_new(void) {
    NzStrArray* a = (NzStrArray*)nz_alloc(sizeof(NzStrArray));
    if (!a) return NULL;
    a->header.refcount = 1;
    a->header.destroy = nz_str_array_destroy;
    return a;
}

void nz_str_array_push(NzStrArray* a, const char* value) {
    if (!a) nz_throw_kind("NullPointerException", "array is null");
    if (a->length >= a->capacity) {
        if (a->capacity > INT32_MAX / 2 || a->capacity < 0) {
            nz_throw_kind("OutOfMemoryException", "string array capacity overflow");
        }
        int64_t new_cap = a->capacity == 0 ? 4 : a->capacity * 2;
        if ((size_t)new_cap > SIZE_MAX / sizeof(char*)) {
            nz_throw_kind("OutOfMemoryException", "string array too large");
        }
        char** nd = (char**)realloc(a->data, (size_t)new_cap * sizeof(char*));
        if (!nd) nz_throw_kind("OutOfMemoryException", "out of memory");
        a->data = nd;
        a->capacity = new_cap;
    }
    a->data[a->length++] = value ? strdup(value) : NULL;
}

const char* nz_str_array_get(NzStrArray* a, int64_t index) {
    if (!a || index < 0 || index >= a->length)
        nz_throw_kind("ArrayOutOfBoundsException", "array index out of bounds");
    return a->data[index] ? nz_str_dup(a->data[index]) : NULL;
}

void nz_str_array_remove(NzStrArray* a, int64_t index) {
    if (!a || index < 0 || index >= a->length)
        nz_throw_kind("ArrayOutOfBoundsException", "array index out of bounds");
    free(a->data[index]);
    for (int32_t i = index; i < a->length - 1; ++i) {
        a->data[i] = a->data[i + 1];
    }
    a->data[a->length - 1] = NULL;
    a->length--;
}
void nz_str_array_remove_value(NzStrArray* a, const char* value) {
    if (!a) nz_throw_kind("NullPointerException", "array is null");
    for (int32_t i = 0; i < a->length; ++i) {
        if ((!a->data[i] && !value) || (a->data[i] && value && strcmp(a->data[i], value) == 0)) {
            nz_str_array_remove(a, i);
            return;
        }
    }
    nz_throw_kind("NoSuchElementException", "array value not found");
}

void nz_str_array_set(NzStrArray* a, int64_t index, const char* value) {
    if (!a || index < 0 || index >= a->length)
        nz_throw_kind("ArrayOutOfBoundsException", "array index out of bounds");
    char* copy = value ? nz_str_dup(value) : NULL; /* duplicate first: value may alias the old element */
    if (value && !copy) nz_throw_kind("OutOfMemoryException", "cannot copy string array value");
    free(a->data[index]);
    a->data[index] = copy;
}

bool nz_str_equals(const char* a, const char* b) {
    if (!a || !b) return a == b;
    return strcmp(a, b) == 0;
}

/* Ordering for < <= > >= : byte order, which for UTF-8 is code point order. */
int64_t nz_str_compare(const char* a, const char* b) {
    if (!a || !b) nz_throw_kind("NullPointerException", "cannot order a null string");
    int r = strcmp(a, b);
    return (r > 0) - (r < 0);
}

void nz_check_divisor(int64_t d) {
    if (d == 0) nz_throw_kind("DivisionByZeroException", "division by zero");
}

int64_t nz_str_array_length(NzStrArray* a) {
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

char* nz_str_from_int(int64_t v) {
    char buf[32];
    snprintf(buf, sizeof(buf), "%" PRId64, v);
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

void nz_write_int(int64_t v) {
    printf("%" PRId64 "\n", v);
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
        nz_try_chunks[c] = (NzTryFrame*)NZ_CALLOC_ROOT(NZ_TRY_CHUNK, sizeof(NzTryFrame));
        if (!nz_try_chunks[c]) {
            fprintf(stderr, "nz: out of memory (try stack)\n");
            abort();
        }
    }
    return &nz_try_chunks[c][i % NZ_TRY_CHUNK];
}

/* Frames are uncollectable and thread-local: a finishing thread must free its own,
 * otherwise every thread ever started leaks one chunk. */
static void nz_try_release_thread(void) {
    for (int c = 0; c < NZ_TRY_MAX_CHUNKS && nz_try_chunks[c]; ++c) {
        free(nz_try_chunks[c]);
        nz_try_chunks[c] = NULL;
    }
    nz_try_sp = 0;
}

/* Memory of objects created by generated code (new, struct, thread argument blocks). */
void* nz_object_new(int64_t size) {
    void* p = malloc((size_t)(size > 0 ? size : 1));
    if (!p) {
        fprintf(stderr, "nz: out of memory\n");
        abort();
    }
    return p;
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
    /* Legacy unprefixed messages kept for any remaining call sites / older binaries. */
    if (strcmp(msg, "division by zero") == 0) return "DivisionByZeroException";
    if (strcmp(msg, "array index out of bounds") == 0) return "ArrayOutOfBoundsException";
    if (strcmp(msg, "array value not found") == 0) return "NoSuchElementException";
    if (strcmp(msg, "out of memory") == 0) return "OutOfMemoryException";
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
 * Pseudo-random – Linear Congruential Generator
 * ================================================================ */
static volatile int32_t nz_rng_state = 1;   /* shared by all threads: updated with a CAS loop */

void nz_rand_seed(int32_t seed) {
    if (seed == 0) seed = 1;
    while (1) {
        int32_t old = nz_atomic_load32(&nz_rng_state);
        if (nz_atomic_cas32(&nz_rng_state, old, seed)) break;
    }
}

int32_t nz_rand(void) {
    /* Numerical Recipes LCG */
    uint32_t next;
    while (1) {
        int32_t old = nz_atomic_load32(&nz_rng_state);
        next = (uint32_t)old * 1664525u + 1013904223u;
        if (nz_atomic_cas32(&nz_rng_state, old, (int32_t)next)) break;
    }
    return (int32_t)(next >> 1); /* 0 .. 2^31-1 */
}

double nz_rand_double(void) {
    return (double)nz_rand() / 2147483647.0;
}

int64_t nz_rand_range(int64_t lo, int64_t hi) {
    if (hi < lo) {
        int64_t t = lo; lo = hi; hi = t;
    }
    if (lo == hi) return lo;
    uint64_t span = (uint64_t)hi - (uint64_t)lo + 1u;   /* 0 means the whole 64-bit range */
    uint64_t r = (uint64_t)nz_rand();                   /* 31 random bits per draw */
    if (span == 0 || span > (UINT64_C(1) << 31)) {
        r = (r << 31) | (uint64_t)nz_rand();
        r = (r << 2) | ((uint64_t)nz_rand() & 3u);
    }
    if (span != 0) r %= span;
    return (int64_t)((uint64_t)lo + r);
}

/* ================================================================
 * String methods
 * ================================================================ */
#include <ctype.h>
#include <errno.h>
#include <math.h>

int64_t nz_str_length(const char* s) {
    return s ? (int32_t)strlen(s) : 0;
}

bool nz_str_starts_with(const char* s, const char* prefix) {
    if (!s) s = "";
    if (!prefix) prefix = "";
    size_t n = strlen(prefix);
    return strncmp(s, prefix, n) == 0;
}

bool nz_str_ends_with(const char* s, const char* suffix) {
    if (!s) s = "";
    if (!suffix) suffix = "";
    size_t ls = strlen(s);
    size_t lf = strlen(suffix);
    if (lf > ls) return false;
    return strcmp(s + (ls - lf), suffix) == 0;
}

char* nz_str_substring(const char* s, int64_t beginIndex) {
    if (!s) s = "";
    int32_t len = (int32_t)strlen(s);
    if (beginIndex < 0) beginIndex = 0;
    if (beginIndex > len) beginIndex = len;
    return nz_str_dup(s + beginIndex);
}

char* nz_str_substring2(const char* s, int64_t beginIndex, int64_t endIndex) {
    if (!s) s = "";
    int32_t len = (int32_t)strlen(s);
    if (beginIndex < 0) beginIndex = 0;
    if (endIndex > len) endIndex = len;
    if (beginIndex > endIndex) beginIndex = endIndex;
    int32_t n = endIndex - beginIndex;
    char* out = (char*)malloc((size_t)n + 1);
    if (!out) return nz_str_dup("");
    memcpy(out, s + beginIndex, (size_t)n);
    out[n] = '\0';
    return out;
}

int32_t nz_str_index_of(const char* s, const char* needle) {
    if (!s) s = "";
    if (!needle || !needle[0]) return 0;
    const char* p = strstr(s, needle);
    if (!p) return -1;
    return (int32_t)(p - s);
}

int32_t nz_str_index_of_from(const char* s, const char* needle, int64_t from) {
    if (!s) s = "";
    int64_t len = (int64_t)strlen(s);
    if (from < 0) from = 0;
    if (from > len) from = len;
    if (!needle || !needle[0]) return (int32_t)from;
    const char* p = strstr(s + from, needle);
    if (!p) return -1;
    return (int32_t)(p - s);
}

int32_t nz_str_last_index_of(const char* s, const char* needle) {
    if (!s) s = "";
    if (!needle || !needle[0]) return (int32_t)strlen(s);
    size_t nlen = strlen(needle);
    size_t slen = strlen(s);
    if (nlen > slen) return -1;
    for (int32_t i = (int32_t)(slen - nlen); i >= 0; --i) {
        if (strncmp(s + i, needle, nlen) == 0) return i;
    }
    return -1;
}

char* nz_str_to_lower(const char* s) {
    if (!s) s = "";
    size_t n = strlen(s);
    char* out = (char*)malloc(n + 1);
    if (!out) return nz_str_dup("");
    for (size_t i = 0; i < n; ++i)
        out[i] = (char)tolower((unsigned char)s[i]);
    out[n] = '\0';
    return out;
}

char* nz_str_to_upper(const char* s) {
    if (!s) s = "";
    size_t n = strlen(s);
    char* out = (char*)malloc(n + 1);
    if (!out) return nz_str_dup("");
    for (size_t i = 0; i < n; ++i)
        out[i] = (char)toupper((unsigned char)s[i]);
    out[n] = '\0';
    return out;
}

/* ================================================================
 * parseInt / parseDouble / radix strings
 * ================================================================ */
int64_t nz_parse_int_base(const char* s, int64_t base) {
    if (base != 2 && base != 8 && base != 10 && base != 16)
        nz_throw("NumberFormatException: unsupported base (use Base.Bin, Oct, Dec or Hex)");
    if (!s) nz_throw("NumberFormatException: null string");
    while (isspace((unsigned char)*s)) ++s;
    if (!*s) nz_throw("NumberFormatException: empty integer");
    errno = 0;
    char* end = NULL;
    long long value = strtoll(s, &end, base);
    if (end == s || errno == ERANGE || value > INT64_MAX || value < INT64_MIN)
        nz_throw("NumberFormatException: invalid integer or 64-bit overflow");
    while (isspace((unsigned char)*end)) ++end;
    if (*end != '\0') nz_throw("NumberFormatException: invalid character in integer");
    return (int64_t)value;
}

int64_t nz_parse_int(const char* s) {
    return nz_parse_int_base(s, 10);
}

char* nz_str_trim(const char* s) {
    if (!s) return nz_str_dup("");
    const unsigned char* begin = (const unsigned char*)s;
    while (*begin && isspace(*begin)) ++begin;
    const unsigned char* end = begin + strlen((const char*)begin);
    while (end > begin && isspace(end[-1])) --end;
    size_t n = (size_t)(end - begin);
    char* result = (char*)malloc(n + 1);
    if (!result) return nz_str_dup("");
    memcpy(result, begin, n);
    result[n] = '\0';
    return result;
}

bool nz_str_is_empty(const char* s) {
    return !s || s[0] == '\0';
}

double nz_parse_double(const char* s) {
    if (!s || !*s) return 0.0;
    char* end = NULL;
    errno = 0;
    double v = strtod(s, &end);
    if (end == s) return 0.0;
    return v;
}

/* Two's complement over 64 bits, no prefix (Java Long.toBinaryString / toHexString style). */
char* nz_to_binary_string(int64_t v) {
    uint64_t u = (uint64_t)v;
    char buf[65];
    char* p = buf + sizeof(buf) - 1;
    *p = '\0';
    do {
        *--p = (char)('0' + (u & 1u));
        u >>= 1;
    } while (u);
    return nz_str_dup(p);
}

char* nz_to_hex_string(int64_t v) {
    char buf[17];
    snprintf(buf, sizeof(buf), "%" PRIx64, (uint64_t)v);
    return nz_str_dup(buf);
}

char* nz_to_octal_string(int64_t v) {
    char buf[23];
    snprintf(buf, sizeof(buf), "%" PRIo64, (uint64_t)v);
    return nz_str_dup(buf);
}

/* toString(int, base): signed ("-1010"), upper-case hexadecimal, no prefix. */
char* nz_int_to_base(int64_t v, int64_t base) {
    if (base != 2 && base != 8 && base != 10 && base != 16)
        nz_throw("toString: base must be Base.Bin, Base.Oct, Base.Dec or Base.Hex");
    char buf[66]; /* sign + 64 binary digits + NUL */
    char* p = buf + sizeof(buf) - 1;
    uint64_t u = v < 0 ? 0u - (uint64_t)v : (uint64_t)v; /* safe for INT64_MIN */
    *p = '\0';
    do {
        *--p = "0123456789ABCDEF"[u % (uint64_t)base];
        u /= (uint64_t)base;
    } while (u);
    if (v < 0) *--p = '-';
    return nz_str_dup(p);
}

/* ================================================================
 * Files (lib/io.nz). Paths are UTF-8; content is read/written as-is.
 * ================================================================ */
static void nz_file_error(const char* what, const char* path) {
    char buf[1024];
    snprintf(buf, sizeof(buf), "FileException: %s '%s': %s", what, path ? path : "null",
             path ? strerror(errno) : "path is null");
    nz_throw(buf);
}

#ifdef _WIN32
static wchar_t* nz_wide(const char* s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    wchar_t* w = (wchar_t*)malloc((size_t)(n > 0 ? n : 1) * sizeof(wchar_t));
    if (!w) return NULL;
    w[0] = 0;
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}
#endif

static FILE* nz_fopen(const char* path, const char* mode) {
#ifdef _WIN32
    wchar_t* wp = nz_wide(path);
    wchar_t* wm = nz_wide(mode);
    FILE* f = (wp && wm) ? _wfopen(wp, wm) : NULL;
    free(wp);
    free(wm);
    return f;
#else
    return fopen(path, mode);
#endif
}

void nz_file_write(const char* path, const char* content, int32_t mode) {
    if (!path) nz_file_error("cannot write", path);
    if (mode != 0 && mode != 1) nz_throw("FileException: invalid FileMode");
    FILE* f = nz_fopen(path, mode == 1 ? "ab" : "wb");
    if (!f) nz_file_error("cannot open", path);
    if (!content) content = "";
    size_t n = strlen(content);
    bool ok = fwrite(content, 1, n, f) == n;
    if (fclose(f) != 0) ok = false;
    if (!ok) nz_file_error("cannot write", path);
}

char* nz_file_read(const char* path) {
    if (!path) nz_file_error("cannot read", path);
    FILE* f = nz_fopen(path, "rb");
    if (!f) nz_file_error("cannot open", path);
    size_t len = 0, cap = 4096;
    char* buf = (char*)malloc(cap);
    while (buf) {
        len += fread(buf + len, 1, cap - len - 1, f);
        if (len < cap - 1) break;
        cap *= 2;
        char* bigger = (char*)realloc(buf, cap);
        if (!bigger) free(buf);
        buf = bigger;
    }
    bool failed = ferror(f) != 0;
    fclose(f);
    if (!buf) nz_throw("FileException: out of memory");
    if (failed) {
        free(buf);
        nz_file_error("cannot read", path);
    }
    buf[len] = '\0';
    return buf;
}

bool nz_file_exists(const char* path) {
    if (!path) return false;
#ifdef _WIN32
    wchar_t* wp = nz_wide(path);
    struct _stat64 st;
    bool ok = wp && _wstat64(wp, &st) == 0 && (st.st_mode & _S_IFMT) == _S_IFREG;
    free(wp);
    return ok;
#else
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
#endif
}

/* ---- Binary file (int[] of 0..255) ---- */
void nz_file_write_bytes(const char* path, NzIntArray* bytes, int32_t mode) {
    if (!path) nz_file_error("cannot write", path);
    if (mode != 0 && mode != 1) nz_throw("FileException: invalid FileMode");
    FILE* f = nz_fopen(path, mode == 1 ? "ab" : "wb");
    if (!f) nz_file_error("cannot open", path);
    bool ok = true;
    if (bytes && bytes->length > 0 && bytes->data) {
        for (int32_t i = 0; i < bytes->length; ++i) {
            unsigned char b = (unsigned char)(bytes->data[i] & 0xFF);
            if (fwrite(&b, 1, 1, f) != 1) { ok = false; break; }
        }
    }
    if (fclose(f) != 0) ok = false;
    if (!ok) nz_file_error("cannot write", path);
}

NzIntArray* nz_file_read_bytes(const char* path) {
    if (!path) nz_file_error("cannot read", path);
    FILE* f = nz_fopen(path, "rb");
    if (!f) nz_file_error("cannot open", path);
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); nz_file_error("cannot seek", path); }
    long sz = ftell(f);
    if (sz < 0) { fclose(f); nz_file_error("cannot size", path); }
    if (fseek(f, 0, SEEK_SET) != 0) { fclose(f); nz_file_error("cannot seek", path); }
    NzIntArray* arr = nz_int_array_new();
    if (!arr) { fclose(f); nz_throw("FileException: out of memory"); }
    for (long i = 0; i < sz; ++i) {
        unsigned char b = 0;
        if (fread(&b, 1, 1, f) != 1) {
            bool failed = ferror(f) != 0;
            fclose(f);
            if (failed) nz_file_error("cannot read", path);
            break;
        }
        nz_int_array_push(arr, (int32_t)b);
    }
    fclose(f);
    return arr;
}

int64_t nz_file_size(const char* path) {
    if (!path) return -1;
#ifdef _WIN32
    wchar_t* wp = nz_wide(path);
    struct _stat64 st;
    int rc = wp ? _wstat64(wp, &st) : -1;
    free(wp);
    if (rc != 0 || (st.st_mode & _S_IFMT) != _S_IFREG) return -1;
    return (int64_t)st.st_size;
#else
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return -1;
    return (int64_t)st.st_size;
#endif
}

/* ================================================================
 * Object checks, 64-bit arrays
 * ================================================================ */
void nz_check_object(const void* p) {
    if (!p) nz_throw_kind("NullPointerException", "object is null");
}
char* nz_str_from_bool8(uint8_t v) { return nz_str_dup(v ? "true" : "false"); }
const char* nz_str_or_null(const char* s) { return s ? s : "null"; }

const char* nz_obj_to_string(void* obj, int32_t slot) {
    if (!obj) return "null";
    void** vtable = *(void***)obj;
    return ((const char* (*)(void*))vtable[slot])(obj);
}

int64_t nz_wide_array_get(void* p, int64_t i);

/* Growable text buffer for nz_array_to_string. */
typedef struct { char* p; size_t len, cap; } NzText;

static void nz_text_add(NzText* t, const char* s) {
    size_t n = strlen(s);
    if (t->len + n + 1 > t->cap) {
        size_t cap = t->cap ? t->cap : 64;
        while (cap < t->len + n + 1) cap *= 2;
        char* p = (char*)realloc(t->p, cap);
        if (!p) nz_throw_kind("OutOfMemoryException", "out of memory");
        t->p = p;
        t->cap = cap;
    }
    memcpy(t->p + t->len, s, n + 1);
    t->len += n;
}

static void nz_text_add_array(NzText* t, void* arr, const char* desc) {
    if (!arr) { nz_text_add(t, "null"); return; }
    int64_t n = nz_int_array_length((NzIntArray*)arr);
    nz_text_add(t, "[");
    for (int64_t i = 0; i < n; i++) {
        if (i) nz_text_add(t, ", ");
        if (*desc == 'i' || *desc == 'b') {
            int64_t v = nz_int_array_get((NzIntArray*)arr, i);
            if (*desc == 'b') nz_text_add(t, v ? "true" : "false");
            else { char* s = nz_str_from_int(v); nz_text_add(t, s); free(s); }
        } else if (*desc == 's') {
            const char* s = nz_str_array_get((NzStrArray*)arr, i);
            nz_text_add(t, s ? s : "null");
            free((void*)s);
        } else {
            int64_t w = nz_wide_array_get(arr, i);
            if (*desc == 'd') {
                double d;
                memcpy(&d, &w, sizeof d);
                char* s = nz_str_from_double(d);
                nz_text_add(t, s);
                free(s);
            } else if (*desc == 'e') {
                char* s = nz_str_from_int(w);
                nz_text_add(t, s);
                free(s);
            } else if (*desc == '[') {
                nz_text_add_array(t, (void*)(intptr_t)w, desc + 1);
            } else if (*desc == 'o') {
                const char* s = nz_obj_to_string((void*)(intptr_t)w, (int32_t)atoi(desc + 1));
                nz_text_add(t, s ? s : "null");
            } else {
                nz_text_add(t, w ? "<object>" : "null");
            }
        }
    }
    nz_text_add(t, "]");
}

char* nz_array_to_string(void* arr, const char* desc) {
    NzText t = {0, 0, 0};
    nz_text_add_array(&t, arr, desc);
    return t.p;
}

/* Same layout as NzIntArray (length / isEmpty work on every array), 64-bit slots. */
typedef struct { NzObject header; int64_t* data; int64_t length; int64_t capacity; } NzWideArray;
_Static_assert(offsetof(NzWideArray, length) == offsetof(NzIntArray, length) &&
               offsetof(NzStrArray, length) == offsetof(NzIntArray, length) &&
               sizeof(((NzStrArray*)0)->length) == sizeof(((NzIntArray*)0)->length) &&
               sizeof(((NzWideArray*)0)->length) == sizeof(((NzIntArray*)0)->length),
               "all array kinds must share the length layout");

static void nz_wide_array_destroy(NzObject* obj) {
    NzWideArray* a = (NzWideArray*)obj;
    free(a->data);
    nz_free(a, sizeof(NzWideArray));
}

void* nz_wide_array_new(void) {
    NzWideArray* a = (NzWideArray*)nz_alloc(sizeof(NzWideArray));
    if (a) {
        a->header.refcount = 1;
        a->header.destroy = nz_wide_array_destroy;
    }
    return a;
}

void nz_wide_array_push(void* p, int64_t v) {
    NzWideArray* a = (NzWideArray*)p;
    if (!a) nz_throw_kind("NullPointerException", "array is null");
    if (a->length >= a->capacity) {
        if (a->capacity > INT32_MAX / 2 || a->capacity < 0) {
            nz_throw_kind("OutOfMemoryException", "wide array capacity overflow");
        }
        int64_t cap = a->capacity ? a->capacity * 2 : 4;
        if ((size_t)cap > SIZE_MAX / sizeof(int64_t)) {
            nz_throw_kind("OutOfMemoryException", "wide array too large");
        }
        int64_t* d = (int64_t*)realloc(a->data, (size_t)cap * sizeof(int64_t));
        if (!d) nz_throw_kind("OutOfMemoryException", "out of memory");
        a->data = d;
        a->capacity = cap;
    }
    a->data[a->length++] = v;
}

static NzWideArray* nz_wide_at(void* p, int64_t i) {
    NzWideArray* a = (NzWideArray*)p;
    if (!a || i < 0 || i >= a->length)
        nz_throw_kind("ArrayOutOfBoundsException", "array index out of bounds");
    return a;
}
int64_t nz_wide_array_get(void* p, int64_t i) { return nz_wide_at(p, i)->data[i]; }
void nz_wide_array_set(void* p, int64_t i, int64_t v) { nz_wide_at(p, i)->data[i] = v; }
void nz_wide_array_remove(void* p, int64_t i) {
    NzWideArray* a = nz_wide_at(p, i);
    memmove(a->data + i, a->data + i + 1, (size_t)(a->length - i - 1) * sizeof(int64_t));
    a->length--;
}
void nz_wide_array_remove_value(void* p, int64_t value) {
    NzWideArray* a = (NzWideArray*)p;
    if (!a) nz_throw_kind("NullPointerException", "array is null");
    for (int32_t i = 0; i < a->length; ++i) {
        if (a->data[i] == value) { nz_wide_array_remove(p, i); return; }
    }
    nz_throw_kind("NoSuchElementException", "array value not found");
}

/* ================================================================
 * Threads and locks (pthread / Win32)
 * ================================================================ */
typedef struct {
    void (*entry)(void*);
    void* args;
    int started;
    int finished;
    char* errKind;      /* set when the body ended with an uncaught exception */
    char* errMsg;
#ifdef _WIN32
    SRWLOCK mutex;              /* SRWLOCK / CONDITION_VARIABLE need no destroy call */
    CONDITION_VARIABLE done;
#else
    pthread_mutex_t mutex;
    pthread_cond_t done;
#endif
} NzThread;

/* Runs the thread body inside its own try frame: an exception that nobody catches
 * ends this thread only (message on stderr, like Java), never the whole process. */
static void nz_thread_run(NzThread* t) {
    jmp_buf* env = (jmp_buf*)nz_try_push();
#ifdef _WIN32
    if (setjmp(*env) == 0) {
#else
    if (_setjmp(*env) == 0) {
#endif
        t->entry(t->args);
        nz_try_end();
    } else {
        {
            const char* k = nz_caught_kind(); const char* m = nz_caught_message();
            t->errKind = (char*)k;   /* rethrown by Future.get() */
            t->errMsg  = (char*)m;
            if (strncmp(m, k, strlen(k)) == 0) fprintf(stderr, "Exception in thread: %s\n", m);   /* message already says "Kind: text" */
            else fprintf(stderr, "Exception in thread: %s: %s\n", k, m);
        }
        nz_try_end();
    }
    nz_try_release_thread();
}

/* Number of running threads: main() waits for all of them before exiting. */
#ifdef _WIN32
static volatile LONG nz_running = 0;
#else
static int nz_running = 0;
static pthread_mutex_t nz_running_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t nz_running_zero = PTHREAD_COND_INITIALIZER;
#endif

#ifdef _WIN32
static DWORD WINAPI nz_thread_main(LPVOID p) {
    NzThread* t = (NzThread*)p;
    nz_thread_run(t);
    AcquireSRWLockExclusive(&t->mutex);
    t->finished = 1;
    WakeAllConditionVariable(&t->done);
    ReleaseSRWLockExclusive(&t->mutex);
    InterlockedDecrement(&nz_running);
    return 0;
}
#else
static void* nz_thread_main(void* p) {
    NzThread* t = (NzThread*)p;
    nz_thread_run(t);
    pthread_mutex_lock(&t->mutex);
    t->finished = 1;
    pthread_cond_broadcast(&t->done);
    pthread_mutex_unlock(&t->mutex);
    pthread_mutex_lock(&nz_running_mutex);
    if (--nz_running == 0) pthread_cond_broadcast(&nz_running_zero);
    pthread_mutex_unlock(&nz_running_mutex);
    return NULL;
}
#endif

void* nz_thread_new(void (*entry)(void*), void* args) {
    NzThread* t = (NzThread*)calloc(1, sizeof(NzThread));
    if (!t) nz_throw("ThreadException: out of memory");
    t->entry = entry;
    t->args = args;
#ifdef _WIN32
    InitializeSRWLock(&t->mutex);
    InitializeConditionVariable(&t->done);
#else
    pthread_mutex_init(&t->mutex, NULL);
    pthread_cond_init(&t->done, NULL);
#endif
    return t;
}

void nz_thread_start(void* p) {
    NzThread* t = (NzThread*)p;
    nz_check_object(t);
    /* atomic: two threads calling start() at once must not both create a thread */
    if (!nz_atomic_cas32((volatile int32_t*)&t->started, 0, 1)) nz_throw("ThreadException: thread already started");
#ifdef _WIN32
    InterlockedIncrement(&nz_running);
    HANDLE h = CreateThread(NULL, 0, nz_thread_main, t, 0, NULL);
    if (!h) { InterlockedDecrement(&nz_running); nz_throw("ThreadException: cannot start thread"); }
    CloseHandle(h);   /* detached: completion is signalled through t->finished */
#else
    pthread_mutex_lock(&nz_running_mutex);
    ++nz_running;
    pthread_mutex_unlock(&nz_running_mutex);
    pthread_t id;
    if (pthread_create(&id, NULL, nz_thread_main, t) != 0) {
        pthread_mutex_lock(&nz_running_mutex);
        --nz_running;
        pthread_mutex_unlock(&nz_running_mutex);
        nz_throw("ThreadException: cannot start thread");
    }
    pthread_detach(id);
#endif
}

void nz_thread_wait(void* p) {
    NzThread* t = (NzThread*)p;
    nz_check_object(t);
    if (!t->started) return;
#ifdef _WIN32
    AcquireSRWLockExclusive(&t->mutex);
    while (!t->finished) SleepConditionVariableSRW(&t->done, &t->mutex, INFINITE, 0);
    ReleaseSRWLockExclusive(&t->mutex);
#else
    pthread_mutex_lock(&t->mutex);
    while (!t->finished) pthread_cond_wait(&t->done, &t->mutex);
    pthread_mutex_unlock(&t->mutex);
#endif
}

bool nz_thread_is_alive(void* p) {
    NzThread* t = (NzThread*)p;
    nz_check_object(t);
    if (!t->started) return false;
#ifdef _WIN32
    AcquireSRWLockExclusive(&t->mutex);
    bool alive = !t->finished;
    ReleaseSRWLockExclusive(&t->mutex);
    return alive;
#else
    pthread_mutex_lock(&t->mutex);
    bool alive = !t->finished;
    pthread_mutex_unlock(&t->mutex);
    return alive;
#endif
}

void nz_threads_wait_all(void) {
#ifdef _WIN32
    while (InterlockedCompareExchange(&nz_running, 0, 0) > 0) Sleep(1);
#else
    pthread_mutex_lock(&nz_running_mutex);
    while (nz_running > 0) pthread_cond_wait(&nz_running_zero, &nz_running_mutex);
    pthread_mutex_unlock(&nz_running_mutex);
#endif
}

/* Exit the process with the given status code (0 = success). */
void nz_exit(int32_t code) {
    exit((int)code);
}

/* Build a string[] from C main's argc/argv (see nz_set_args / nz_args below). */
NzStrArray* nz_args_from_argv(int argc, char** argv) {
    NzStrArray* a = nz_str_array_new();
    if (!a) return NULL;
    for (int i = 0; i < argc; ++i) {
        nz_str_array_push(a, argv[i] ? argv[i] : "");
    }
    return a;
}

/* Command line of the program (System.args() in nz.system): the first element is the program name. */
static int    nz_saved_argc = 0;
static char** nz_saved_argv = NULL;

void nz_set_args(int argc, char** argv) {
#ifdef NZ_GC
    /* NZ is AOT-compiled: never request executable GC pages.
       On macOS arm64 this avoids the fatal "Cannot allocate executable pages". */
    GC_set_pages_executable(0);
    GC_INIT();                      /* first statement of every program */
#endif
    nz_saved_argc = argc;
    nz_saved_argv = argv;
}

NzStrArray* nz_args(void) {
    return nz_args_from_argv(nz_saved_argc, nz_saved_argv);
}

/* ---- Future<T>: a thread that returns a value (nz.system) ----
   The result travels as a 64-bit slot (int, bool, double bits or a pointer). */
typedef struct {
    void* thread;
    int64_t value;
} NzFuture;

void* nz_future_new(void) {
    NzFuture* f = (NzFuture*)calloc(1, sizeof(NzFuture));
    if (!f) nz_throw("ThreadException: out of memory");
    return f;
}

/* Called before the task starts: creates the thread and starts it immediately. */
void nz_future_run(void* p, void (*entry)(void*), void* args) {
    NzFuture* f = (NzFuture*)p;
    nz_check_object(f);
    f->thread = nz_thread_new(entry, args);
    nz_thread_start(f->thread);
}

/* Called by the task itself when the function returns. */
void nz_future_set(void* p, int64_t v) {
    NzFuture* f = (NzFuture*)p;
    f->value = v;
}

/* Waits for the task to finish and returns its result (may be called several times). */
int64_t nz_future_get(void* p) {
    NzFuture* f = (NzFuture*)p;
    nz_check_object(f);
    nz_thread_wait(f->thread);
    NzThread* t = (NzThread*)f->thread;
    if (t->errKind) nz_throw_kind(t->errKind, t->errMsg);   /* the task failed: no fake 0 / null result */
    return f->value;
}

bool nz_future_is_done(void* p) {
    NzFuture* f = (NzFuture*)p;
    nz_check_object(f);
    return !nz_thread_is_alive(f->thread);
}

void nz_thread_sleep(int32_t ms) {
    if (ms < 0) nz_throw("ThreadException: negative sleep time");
#ifdef _WIN32
    Sleep((DWORD)ms);
#else
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {}
#endif
}

/* Re-entrant lock, like Java's ReentrantLock: only the owner may unlock. */
#ifdef _WIN32
typedef struct { CRITICAL_SECTION cs; DWORD owner; int depth; } NzLock;
#else
typedef struct { pthread_mutex_t mutex; } NzLock;
#endif

void* nz_lock_new(void) {
    NzLock* l = (NzLock*)calloc(1, sizeof(NzLock));
    if (!l) nz_throw("LockException: out of memory");
#ifdef _WIN32
    InitializeCriticalSection(&l->cs);
#else
    pthread_mutexattr_t attr;
    pthread_mutexattr_init(&attr);
    pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&l->mutex, &attr);
    pthread_mutexattr_destroy(&attr);
#endif
    return l;
}

void nz_lock_lock(void* p) {
    NzLock* l = (NzLock*)p;
    nz_check_object(l);
#ifdef _WIN32
    EnterCriticalSection(&l->cs);
    l->owner = GetCurrentThreadId();
    l->depth++;
#else
    pthread_mutex_lock(&l->mutex);
#endif
}

void nz_lock_unlock(void* p) {
    NzLock* l = (NzLock*)p;
    nz_check_object(l);
#ifdef _WIN32
    if (l->owner != GetCurrentThreadId()) nz_throw("LockException: lock not held by this thread");
    if (--l->depth == 0) l->owner = 0;
    LeaveCriticalSection(&l->cs);
#else
    if (pthread_mutex_unlock(&l->mutex) != 0) nz_throw("LockException: lock not held by this thread");
#endif
}

/* Local date and time: [year, month, day, hour, minute, second] */
NzIntArray* nz_now(void) {
    time_t now = time(NULL);
    struct tm tmv;
#ifdef _WIN32
    localtime_s(&tmv, &now);
#else
    localtime_r(&now, &tmv);
#endif
    NzIntArray* a = nz_int_array_new();
    int32_t parts[6] = { tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday, tmv.tm_hour, tmv.tm_min, tmv.tm_sec };
    for (int i = 0; i < 6; ++i) nz_int_array_push(a, parts[i]);
    return a;
}

int64_t nz_char_code(const char* s, int64_t index) {
    if (!s || index < 0) return 0;
    size_t n = strlen(s);
    if ((size_t)index >= n) return 0;
    return (int32_t)(unsigned char)s[index];
}

char* nz_from_char_code(int64_t code) {
    if (code < 0) code = 0;
    char* s = (char*)malloc(5);
    if (!s) return NULL;
    if (code <= 255) {                       /* byte API (file / cipher code): one raw byte */
        s[0] = (char)(unsigned char)code; s[1] = '\0';
        return s;
    }
    if (code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)) code = 0xFFFD;   /* not a Unicode scalar value */
    if (code <= 0x7FF) {
        s[0] = (char)(0xC0 | (code >> 6));  s[1] = (char)(0x80 | (code & 0x3F)); s[2] = '\0';
    } else if (code <= 0xFFFF) {
        s[0] = (char)(0xE0 | (code >> 12)); s[1] = (char)(0x80 | ((code >> 6) & 0x3F));
        s[2] = (char)(0x80 | (code & 0x3F)); s[3] = '\0';
    } else {
        s[0] = (char)(0xF0 | (code >> 18)); s[1] = (char)(0x80 | ((code >> 12) & 0x3F));
        s[2] = (char)(0x80 | ((code >> 6) & 0x3F)); s[3] = (char)(0x80 | (code & 0x3F)); s[4] = '\0';
    }
    return s;
}

/* ================================================================
 * Additional string methods
 * ================================================================ */
bool nz_str_contains(const char* s, const char* needle) {
    if (!s) s = "";
    if (!needle) needle = "";
    if (!needle[0]) return true;
    return strstr(s, needle) != NULL;
}

char* nz_str_replace(const char* s, const char* from, const char* to) {
    if (!s) s = "";
    if (!from) from = "";
    if (!to) to = "";
    if (!from[0]) return nz_str_dup(s);
    const char* p = strstr(s, from);
    if (!p) return nz_str_dup(s);
    size_t flen = strlen(from);
    size_t tlen = strlen(to);
    size_t prefix = (size_t)(p - s);
    size_t total = prefix + tlen + strlen(p + flen) + 1;
    char* out = (char*)malloc(total);
    if (!out) return nz_str_dup(s);
    memcpy(out, s, prefix);
    memcpy(out + prefix, to, tlen);
    strcpy(out + prefix + tlen, p + flen);
    return out;
}

char* nz_str_replace_all(const char* s, const char* from, const char* to) {
    if (!s) s = "";
    if (!from || !from[0]) return nz_str_dup(s);
    if (!to) to = "";
    size_t flen = strlen(from);
    size_t tlen = strlen(to);
    /* count occurrences */
    int count = 0;
    const char* p = s;
    while ((p = strstr(p, from)) != NULL) {
        count++;
        p += flen;
    }
    if (count == 0) return nz_str_dup(s);
    size_t slen = strlen(s);
    size_t total = slen + (size_t)count * (tlen - flen) + 1;
    char* out = (char*)malloc(total);
    if (!out) return nz_str_dup(s);
    char* dest = out;
    p = s;
    while (*p) {
        if (strncmp(p, from, flen) == 0) {
            memcpy(dest, to, tlen);
            dest += tlen;
            p += flen;
        } else {
            *dest++ = *p++;
        }
    }
    *dest = '\0';
    return out;
}

NzStrArray* nz_str_split(const char* s, const char* delim) {
    NzStrArray* a = nz_str_array_new();
    if (!s) s = "";
    if (!delim || !delim[0]) {
        nz_str_array_push(a, s);
        return a;
    }
    size_t dlen = strlen(delim);
    const char* start = s;
    const char* p;
    while ((p = strstr(start, delim)) != NULL) {
        size_t n = (size_t)(p - start);
        char* part = (char*)malloc(n + 1);
        if (part) {
            memcpy(part, start, n);
            part[n] = '\0';
            nz_str_array_push(a, part);
            free(part);
        }
        start = p + dlen;
    }
    nz_str_array_push(a, start);
    return a;
}

char* nz_str_join(NzStrArray* parts, const char* delim) {
    if (!parts || parts->length == 0) return nz_str_dup("");
    if (!delim) delim = "";
    size_t dlen = strlen(delim);
    size_t total = 1;
    for (int32_t i = 0; i < parts->length; ++i) {
        const char* p = parts->data[i] ? parts->data[i] : "";
        total += strlen(p);
        if (i + 1 < parts->length) total += dlen;
    }
    char* out = (char*)malloc(total);
    if (!out) return nz_str_dup("");
    char* dest = out;
    for (int32_t i = 0; i < parts->length; ++i) {
        const char* p = parts->data[i] ? parts->data[i] : "";
        size_t n = strlen(p);
        memcpy(dest, p, n);
        dest += n;
        if (i + 1 < parts->length) {
            memcpy(dest, delim, dlen);
            dest += dlen;
        }
    }
    *dest = '\0';
    return out;
}

/* Writes at most `need` bytes of `pad`, repeated, cutting only between UTF-8 characters
 * (a multi-byte pad such as "é" is never split). Returns the number of bytes written. */
static size_t nz_pad_fill(char* dest, size_t need, const char* pad) {
    size_t plen = strlen(pad), w = 0, i = 0;
    while (w < need) {
        size_t clen = 1;
        unsigned char c = (unsigned char)pad[i];
        if (c >= 0xF0) clen = 4; else if (c >= 0xE0) clen = 3; else if (c >= 0xC0) clen = 2;
        if (i + clen > plen) clen = plen - i;              /* malformed tail: copy what is there */
        if (w + clen > need) break;                        /* the next character does not fit */
        memcpy(dest + w, pad + i, clen);
        w += clen;
        i += clen;
        if (i >= plen) i = 0;
    }
    return w;
}

char* nz_str_pad_left(const char* s, int64_t width, const char* pad) {
    if (!s) s = "";
    if (!pad || !pad[0]) pad = " ";
    int32_t len = (int32_t)strlen(s);
    if (width <= len) return nz_str_dup(s);
    if (width > INT32_MAX) nz_throw("OutOfMemoryException: padded string would be too long");
    size_t need = (size_t)(width - len);
    char* out = (char*)malloc((size_t)width + 1);
    if (!out) return nz_str_dup(s);
    size_t w = nz_pad_fill(out, need, pad);
    memcpy(out + w, s, (size_t)len);
    out[w + (size_t)len] = '\0';
    return out;
}
char* nz_str_pad_right(const char* s, int64_t width, const char* pad) {
    if (!s) s = "";
    if (!pad || !pad[0]) pad = " ";
    int32_t len = (int32_t)strlen(s);
    if (width <= len) return nz_str_dup(s);
    if (width > INT32_MAX) nz_throw("OutOfMemoryException: padded string would be too long");
    size_t need = (size_t)(width - len);
    char* out = (char*)malloc((size_t)width + 1);
    if (!out) return nz_str_dup(s);
    memcpy(out, s, (size_t)len);
    size_t w = nz_pad_fill(out + len, need, pad);
    out[(size_t)len + w] = '\0';
    return out;
}
char* nz_str_repeat(const char* s, int64_t times) {
    if (!s || times <= 0) return nz_str_dup("");
    size_t n = strlen(s);
    if (n == 0) return nz_str_dup("");
    if ((uint64_t)times > (uint64_t)INT32_MAX / n) nz_throw("OutOfMemoryException: repeated string would be too long");
    char* out = (char*)malloc(n * (size_t)times + 1);
    if (!out) return nz_str_dup("");
    char* dest = out;
    for (int64_t i = 0; i < times; ++i) {
        memcpy(dest, s, n);
        dest += n;
    }
    *dest = '\0';
    return out;
}

/* ================================================================
 * Simple Regex (basic glob-like / literal + * and ? support for demo)
 * For production would use POSIX regex or PCRE. Here a simple matcher.
 * ================================================================ */
struct NzRegex {
    char* pattern;
};

NzRegex* nz_regex_compile(const char* pattern) {
    NzRegex* re = (NzRegex*)malloc(sizeof(NzRegex));
    if (!re) return NULL;
    re->pattern = nz_str_dup(pattern ? pattern : "");
    return re;
}

void nz_regex_free(NzRegex* re) {
    if (!re) return;
    free(re->pattern);
    free(re);
}

/* Very simple: supports literal, . (any), * (any sequence), ? (one char) */
static bool simple_match(const char* pat, const char* text) {
    while (*pat && *text) {
        if (*pat == '*') {
            while (*pat == '*') ++pat;
            if (!*pat) return true;
            while (*text) {
                if (simple_match(pat, text)) return true;
                ++text;
            }
            return false;
        }
        if (*pat == '?' || *pat == *text) {
            ++pat; ++text;
            continue;
        }
        return false;
    }
    while (*pat == '*') ++pat;
    return !*pat && !*text;
}

bool nz_regex_matches(NzRegex* re, const char* text) {
    if (!re || !re->pattern) return false;
    if (!text) text = "";
    return simple_match(re->pattern, text);
}

bool nz_regex_find(NzRegex* re, const char* text) {
    if (!re || !re->pattern) return false;
    if (!text) text = "";
    /* try from every position */
    size_t n = strlen(text);
    for (size_t i = 0; i <= n; ++i) {
        if (simple_match(re->pattern, text + i)) return true;
    }
    return false;
}

NzStrArray* nz_regex_split(NzRegex* re, const char* text) {
    /* for simplicity, fall back to string split on first char of pattern if simple */
    (void)re;
    return nz_str_split(text ? text : "", " ");
}

char* nz_regex_replace(NzRegex* re, const char* text, const char* replacement) {
    if (!re || !text) return nz_str_dup(text ? text : "");
    if (!replacement) replacement = "";
    /* simple: if matches whole, replace whole */
    if (nz_regex_matches(re, text)) return nz_str_dup(replacement);
    return nz_str_dup(text);
}

/* ================================================================
 * DateTime format / parse (subset of patterns: yyyy MM dd HH mm ss)
 * ================================================================ */
char* nz_dt_format(int32_t y, int32_t m, int32_t d, int32_t h, int32_t mi, int32_t s, const char* fmt) {
    if (!fmt) fmt = "yyyy-MM-dd HH:mm:ss";
    size_t cap = strlen(fmt) * 4 + 16;
    if (cap < 256) cap = 256;
    char* out = (char*)malloc(cap);
    if (!out) return nz_str_dup("");
    out[0] = '\0';
    size_t used = 0;
    const char* p = fmt;
    while (*p) {
        char buf[32];
        int n = 0;
        if (strncmp(p, "yyyy", 4) == 0) {
            n = snprintf(buf, sizeof(buf), "%04d", y);
            p += 4;
        } else if (strncmp(p, "MM", 2) == 0) {
            n = snprintf(buf, sizeof(buf), "%02d", m);
            p += 2;
        } else if (strncmp(p, "dd", 2) == 0) {
            n = snprintf(buf, sizeof(buf), "%02d", d);
            p += 2;
        } else if (strncmp(p, "HH", 2) == 0) {
            n = snprintf(buf, sizeof(buf), "%02d", h);
            p += 2;
        } else if (strncmp(p, "mm", 2) == 0) {
            n = snprintf(buf, sizeof(buf), "%02d", mi);
            p += 2;
        } else if (strncmp(p, "ss", 2) == 0) {
            n = snprintf(buf, sizeof(buf), "%02d", s);
            p += 2;
        } else {
            buf[0] = *p++;
            buf[1] = '\0';
            n = 1;
        }
        if (n < 0) n = 0;
        if (used + (size_t)n + 1 > cap) {
            size_t new_cap = cap * 2;
            while (new_cap < used + (size_t)n + 1) new_cap *= 2;
            char* grown = (char*)realloc(out, new_cap);
            if (!grown) break;
            out = grown;
            cap = new_cap;
        }
        memcpy(out + used, buf, (size_t)n);
        used += (size_t)n;
        out[used] = '\0';
    }
    return out;
}

/* Very simple parse expecting yyyy-MM-dd or yyyy-MM-dd HH:mm:ss style */
int32_t* nz_dt_parse(const char* text, const char* fmt) {
    (void)fmt;
    static int32_t parts[6];
    for (int i = 0; i < 6; ++i) parts[i] = 0;
    if (!text) return NULL;
    int y=0,m=0,d=0,h=0,mi=0,s=0;
    if (sscanf(text, "%d-%d-%d %d:%d:%d", &y, &m, &d, &h, &mi, &s) >= 3 ||
        sscanf(text, "%d-%d-%d", &y, &m, &d) >= 3) {
        parts[0]=y; parts[1]=m; parts[2]=d; parts[3]=h; parts[4]=mi; parts[5]=s;
        return parts;
    }
    return NULL;
}

int32_t nz_tz_offset_minutes(void) {
    time_t t = time(NULL);
    struct tm local, utc;
#if defined(_WIN32)
    localtime_s(&local, &t);
    gmtime_s(&utc, &t);
#else
    localtime_r(&t, &local);
    gmtime_r(&t, &utc);
#endif
    int32_t local_sec = local.tm_hour * 3600 + local.tm_min * 60 + local.tm_sec;
    int32_t utc_sec   = utc.tm_hour   * 3600 + utc.tm_min   * 60 + utc.tm_sec;
    int32_t diff = local_sec - utc_sec;
    /* crude day boundary adjust */
    if (diff >  43200) diff -= 86400;
    if (diff < -43200) diff += 86400;
    return diff / 60;
}

/* ================================================================
 * Path API (nz.io.Path) — UTF-8 paths, POSIX + Win32
 * ================================================================ */
char* nz_path_normalize(const char* path) {
    if (!path || !*path) return nz_str_dup(".");
    size_t len = strlen(path);
    char* buf = (char*)malloc(len + 2);
    if (!buf) return nz_str_dup(".");
    /* collapse multiple separators and remove trailing / (except root) */
    size_t j = 0;
    int last_sep = 0;
    for (size_t i = 0; i < len; ++i) {
        char c = path[i];
#ifdef _WIN32
        if (c == '\\') c = '/';
#endif
        if (c == '/') {
            if (last_sep && j > 0) continue;
            last_sep = 1;
        } else {
            last_sep = 0;
        }
        buf[j++] = c;
    }
    if (j > 1 && buf[j-1] == '/') j--;
    if (j == 0) { buf[0] = '.'; j = 1; }
    buf[j] = '\0';
    return buf;
}

char* nz_path_join(const char* a, const char* b) {
    if (!a || !*a) return nz_path_normalize(b ? b : "");
    if (!b || !*b) return nz_path_normalize(a);
    size_t la = strlen(a), lb = strlen(b);
    int need_sep = 1;
    if (a[la-1] == '/' || a[la-1] == '\\') need_sep = 0;
    if (b[0] == '/' || b[0] == '\\') need_sep = 0;
    char* out = (char*)malloc(la + lb + 2);
    if (!out) return nz_str_dup(a);
    memcpy(out, a, la);
    size_t j = la;
    if (need_sep) out[j++] = '/';
    /* skip leading sep on b */
    size_t bi = 0;
    while (b[bi] == '/' || b[bi] == '\\') bi++;
    memcpy(out + j, b + bi, lb - bi + 1);
    char* norm = nz_path_normalize(out);
    free(out);
    return norm;
}

char* nz_path_parent(const char* path) {
    if (!path || !*path) return nz_str_dup(".");
    char* n = nz_path_normalize(path);
    size_t len = strlen(n);
    if (len == 1 && (n[0] == '/' || n[0] == '.')) return n;
#ifdef _WIN32
    if (len >= 2 && n[1] == ':' && (len == 2 || (len == 3 && (n[2]=='/' || n[2]=='\\')))) return n;
#endif
    /* strip trailing name */
    size_t i = len;
    while (i > 0 && n[i-1] != '/' && n[i-1] != '\\') i--;
    if (i == 0) { free(n); return nz_str_dup("."); }
    if (i == 1) { n[1] = '\0'; return n; }
#ifdef _WIN32
    if (i == 3 && n[1] == ':') { n[i] = '\0'; return n; }
#endif
    n[i-1] = '\0';
    return n;
}

char* nz_path_filename(const char* path) {
    if (!path || !*path) return nz_str_dup("");
    const char* last = path;
    for (const char* p = path; *p; ++p) {
        if (*p == '/' || *p == '\\') last = p + 1;
    }
    return nz_str_dup(last);
}

bool nz_path_is_absolute(const char* path) {
    if (!path || !*path) return false;
#ifdef _WIN32
    if ((path[0] == '/' || path[0] == '\\')) return true;
    if (((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z')) &&
        path[1] == ':' && (path[2] == '/' || path[2] == '\\' || path[2] == '\0')) return true;
    return false;
#else
    return path[0] == '/';
#endif
}

bool nz_path_is_file(const char* path) {
    if (!path) return false;
#ifdef _WIN32
    wchar_t* wp = nz_wide(path);
    struct _stat64 st;
    bool ok = wp && _wstat64(wp, &st) == 0 && (st.st_mode & _S_IFMT) == _S_IFREG;
    free(wp);
    return ok;
#else
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
#endif
}

bool nz_path_is_dir(const char* path) {
    if (!path) return false;
#ifdef _WIN32
    wchar_t* wp = nz_wide(path);
    struct _stat64 st;
    bool ok = wp && _wstat64(wp, &st) == 0 && (st.st_mode & _S_IFMT) == _S_IFDIR;
    free(wp);
    return ok;
#else
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
#endif
}

static bool nz_mkdir_one(const char* path) {
#ifdef _WIN32
    wchar_t* wp = nz_wide(path);
    bool ok = wp && _wmkdir(wp) == 0;
    free(wp);
    return ok || (errno == EEXIST);
#else
    return mkdir(path, 0755) == 0 || errno == EEXIST;
#endif
}

bool nz_path_mkdir(const char* path, int32_t recursive) {
    if (!path || !*path) return false;
    if (!recursive) return nz_mkdir_one(path);
    char* n = nz_path_normalize(path);
    size_t len = strlen(n);
    /* create parents */
    for (size_t i = 1; i < len; ++i) {
        if (n[i] == '/' || n[i] == '\\') {
            char save = n[i];
            n[i] = '\0';
            if (strlen(n) > 0 && !nz_path_is_dir(n)) {
                if (!nz_mkdir_one(n)) { free(n); return false; }
            }
            n[i] = save;
        }
    }
    bool ok = nz_mkdir_one(n);
    free(n);
    return ok;
}

static bool nz_remove_file(const char* path) {
#ifdef _WIN32
    wchar_t* wp = nz_wide(path);
    bool ok = wp && _wunlink(wp) == 0;
    free(wp);
    return ok;
#else
    return unlink(path) == 0;
#endif
}

static bool nz_remove_dir(const char* path) {
#ifdef _WIN32
    wchar_t* wp = nz_wide(path);
    bool ok = wp && _wrmdir(wp) == 0;
    free(wp);
    return ok;
#else
    return rmdir(path) == 0;
#endif
}

/* A symbolic link (or Windows reparse point) is removed itself and NEVER followed:
 * following it would delete files outside the directory being removed. */
static bool nz_path_remove_link(const char* path, bool* isLink) {
    *isLink = false;
    size_t n = strlen(path);
    char* p = (char*)malloc(n + 1);
    if (!p) { *isLink = true; return false; }   /* fail closed: delete nothing */
    memcpy(p, path, n + 1);
    /* "link/" and "link/." would resolve to the target: strip those suffixes first */
    for (;;) {
        if (n > 1 && (p[n - 1] == '/'
#ifdef _WIN32
                      || p[n - 1] == '\\'
#endif
                      ) && p[n - 2] != ':') p[--n] = '\0';
        else if (n > 2 && p[n - 1] == '.' && (p[n - 2] == '/'
#ifdef _WIN32
                      || p[n - 2] == '\\'
#endif
                      )) p[--n] = '\0';
        else break;
    }
    bool ok = false;
#ifdef _WIN32
    wchar_t* wp = nz_wide(p);
    DWORD attr = wp ? GetFileAttributesW(wp) : INVALID_FILE_ATTRIBUTES;
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_REPARSE_POINT)) {
        *isLink = true;
        ok = (attr & FILE_ATTRIBUTE_DIRECTORY) ? nz_remove_dir(p) : nz_remove_file(p);
    }
    free(wp);
#else
    struct stat st;
    if (lstat(p, &st) == 0 && S_ISLNK(st.st_mode)) {
        *isLink = true;
        ok = nz_remove_file(p);
    }
#endif
    free(p);
    return ok;
}

bool nz_path_remove(const char* path, int32_t recursive) {
    if (!path || !*path) return false;
    bool isLink;
    bool removed = nz_path_remove_link(path, &isLink);
    if (isLink) return removed;
    if (nz_path_is_file(path)) return nz_remove_file(path);
    if (!nz_path_is_dir(path)) return false;
    if (!recursive) return nz_remove_dir(path);
    /* recursive: list + remove children */
    NzStrArray* kids = nz_path_list_dir(path);
    if (kids) {
        for (int32_t i = 0; i < kids->length; ++i) {
            const char* name = kids->data[i];
            if (!name || strcmp(name, ".") == 0 || strcmp(name, "..") == 0) continue;
            char* child = nz_path_join(path, name);
            nz_path_remove(child, 1);
            free(child);
        }
        nz_release((NzObject*)kids);
    }
    return nz_remove_dir(path);
}

NzStrArray* nz_path_list_dir(const char* path) {
    NzStrArray* arr = nz_str_array_new();
    if (!path) return arr;
#ifdef _WIN32
    char pattern[MAX_PATH];
    snprintf(pattern, sizeof(pattern), "%s\\*", path);
    wchar_t* wp = nz_wide(pattern);
    WIN32_FIND_DATAW fd;
    HANDLE h = wp ? FindFirstFileW(wp, &fd) : INVALID_HANDLE_VALUE;
    free(wp);
    if (h == INVALID_HANDLE_VALUE) return arr;
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        int n = WideCharToMultiByte(CP_UTF8, 0, fd.cFileName, -1, NULL, 0, NULL, NULL);
        char* utf = (char*)malloc((size_t)n);
        if (utf) {
            WideCharToMultiByte(CP_UTF8, 0, fd.cFileName, -1, utf, n, NULL, NULL);
            nz_str_array_push(arr, utf);
            free(utf);
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
#else
    DIR* d = opendir(path);
    if (!d) return arr;
    struct dirent* ent;
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        nz_str_array_push(arr, ent->d_name);
    }
    closedir(d);
#endif
    return arr;
}

char* nz_path_cwd(void) {
#ifdef _WIN32
    wchar_t wbuf[MAX_PATH];
    if (!_wgetcwd(wbuf, MAX_PATH)) return nz_str_dup(".");
    int n = WideCharToMultiByte(CP_UTF8, 0, wbuf, -1, NULL, 0, NULL, NULL);
    char* utf = (char*)malloc((size_t)n);
    if (!utf) return nz_str_dup(".");
    WideCharToMultiByte(CP_UTF8, 0, wbuf, -1, utf, n, NULL, NULL);
    return utf;
#else
    char buf[PATH_MAX];
    if (!getcwd(buf, sizeof(buf))) return nz_str_dup(".");
    return nz_str_dup(buf);
#endif
}

char* nz_path_absolute(const char* path) {
    if (!path) return nz_path_cwd();
    if (nz_path_is_absolute(path)) return nz_path_normalize(path);
    char* cwd = nz_path_cwd();
    char* joined = nz_path_join(cwd, path);
    free(cwd);
    return joined;
}

bool nz_path_copy(const char* src, const char* dst) {
    if (!src || !dst) return false;
    FILE* in = nz_fopen(src, "rb");
    if (!in) return false;
    FILE* out = nz_fopen(dst, "wb");
    if (!out) { fclose(in); return false; }
    char buf[8192];
    size_t n;
    bool ok = true;
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
        if (fwrite(buf, 1, n, out) != n) { ok = false; break; }
    }
    if (ferror(in)) ok = false;
    fclose(in);
    if (fclose(out) != 0) ok = false;
    return ok;
}

bool nz_path_rename(const char* src, const char* dst) {
    if (!src || !dst) return false;
#ifdef _WIN32
    wchar_t* ws = nz_wide(src);
    wchar_t* wd = nz_wide(dst);
    bool ok = ws && wd && MoveFileExW(ws, wd, MOVEFILE_REPLACE_EXISTING) != 0;
    free(ws); free(wd);
    return ok;
#else
    return rename(src, dst) == 0;
#endif
}

char* nz_path_home(void) {
#ifdef _WIN32
    const char* h = getenv("USERPROFILE");
    if (!h) h = getenv("HOME");
    return nz_str_dup(h ? h : ".");
#else
    const char* h = getenv("HOME");
    return nz_str_dup(h ? h : ".");
#endif
}

char* nz_path_temp_dir(void) {
#ifdef _WIN32
    wchar_t wbuf[MAX_PATH];
    DWORD n = GetTempPathW(MAX_PATH, wbuf);
    if (n == 0 || n >= MAX_PATH) return nz_str_dup(".");
    int u = WideCharToMultiByte(CP_UTF8, 0, wbuf, -1, NULL, 0, NULL, NULL);
    char* utf = (char*)malloc((size_t)u);
    if (!utf) return nz_str_dup(".");
    WideCharToMultiByte(CP_UTF8, 0, wbuf, -1, utf, u, NULL, NULL);
    /* strip trailing slash */
    size_t len = strlen(utf);
    if (len > 1 && (utf[len-1] == '\\' || utf[len-1] == '/')) utf[len-1] = '\0';
    return utf;
#else
    const char* t = getenv("TMPDIR");
    if (!t) t = "/tmp";
    return nz_str_dup(t);
#endif
}

/* ================================================================
 * Process API
 * ================================================================ */
#define NZ_MAX_PROCS 64
typedef struct {
    int used;
#ifdef _WIN32
    PROCESS_INFORMATION pi;
#else
    pid_t pid;
    int   reaped;      /* is_running() already collected the child: keep its exit code for wait() */
    int   exit_code;
#endif
} NzProcSlot;

static NzProcSlot g_procs[NZ_MAX_PROCS];
#ifdef _WIN32
static volatile LONG g_proc_lock = 0;
static void nz_proc_lock(void)   { while (InterlockedCompareExchange(&g_proc_lock, 1, 0) != 0) Sleep(0); }
static void nz_proc_unlock(void) { InterlockedExchange(&g_proc_lock, 0); }
#else
static pthread_mutex_t g_proc_mutex = PTHREAD_MUTEX_INITIALIZER;
static void nz_proc_lock(void)   { pthread_mutex_lock(&g_proc_mutex); }
static void nz_proc_unlock(void) { pthread_mutex_unlock(&g_proc_mutex); }
#endif
/* Output of the last exec(): per thread, so that two threads calling exec() never see each other's text. */
static NZ_TLS char* g_last_stdout = NULL;
static NZ_TLS char* g_last_stderr = NULL;
static int nz_proc_alloc(void) {
    int found = -1;
    nz_proc_lock();
    for (int i = 0; i < NZ_MAX_PROCS; ++i) {
        if (!g_procs[i].used) {
            memset(&g_procs[i], 0, sizeof(g_procs[i]));
            g_procs[i].used = 1;
            found = i;
            break;
        }
    }
    nz_proc_unlock();
    return found;
}

static void nz_proc_free_slot(int id) {
    if (id < 0 || id >= NZ_MAX_PROCS) return;
    nz_proc_lock();
    g_procs[id].used = 0;
    nz_proc_unlock();
}

int32_t nz_proc_spawn(const char* cmd, NzStrArray* args, const char* workDir) {
    if (!cmd || !*cmd) return -1;
    int id = nz_proc_alloc();
    if (id < 0) return -1;

#ifdef _WIN32
    /* build command line */
    size_t total = strlen(cmd) + 3;
    if (args) {
        for (int32_t i = 0; i < args->length; ++i) {
            const char* a = args->data[i];
            total += (a ? strlen(a) : 0) + 3;
        }
    }
    char* cmdline = (char*)malloc(total + 8);
    if (!cmdline) { nz_proc_free_slot(id); return -1; }
    char* p = cmdline;
    *p++ = '"';
    strcpy(p, cmd); p += strlen(cmd);
    *p++ = '"';
    if (args) {
        for (int32_t i = 0; i < args->length; ++i) {
            *p++ = ' ';
            *p++ = '"';
            if (args->data[i]) { strcpy(p, args->data[i]); p += strlen(args->data[i]); }
            *p++ = '"';
        }
    }
    *p = '\0';

    STARTUPINFOA si;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    ZeroMemory(&g_procs[id].pi, sizeof(PROCESS_INFORMATION));
    BOOL ok = CreateProcessA(NULL, cmdline, NULL, NULL, FALSE, 0, NULL,
                             (workDir && *workDir) ? workDir : NULL,
                             &si, &g_procs[id].pi);
    free(cmdline);
    if (!ok) { nz_proc_free_slot(id); return -1; }
    return id;
#else
    int argc = 1 + (args ? args->length : 0);
    char** argv = (char**)calloc((size_t)argc + 1, sizeof(char*));
    if (!argv) { nz_proc_free_slot(id); return -1; }
    argv[0] = (char*)cmd;
    if (args) {
        for (int32_t i = 0; i < args->length; ++i)
            argv[i+1] = (char*)(args->data[i] ? args->data[i] : "");
    }
    pid_t pid = fork();
    if (pid < 0) { free(argv); nz_proc_free_slot(id); return -1; }
    if (pid == 0) {
        /* child: only async-signal-safe calls from here to exec */
        if (workDir && *workDir && chdir(workDir) != 0) _exit(127);
        execvp(cmd, argv);
        _exit(127);
    }
    free(argv);
    g_procs[id].pid = pid;
    return id;
#endif
}

bool nz_proc_is_running(int32_t handleId) {
    if (handleId < 0 || handleId >= NZ_MAX_PROCS || !g_procs[handleId].used) return false;
#ifdef _WIN32
    DWORD code = 0;
    if (!GetExitCodeProcess(g_procs[handleId].pi.hProcess, &code)) return false;
    return code == STILL_ACTIVE;
#else
    if (g_procs[handleId].reaped) return false;
    int status = 0;
    pid_t r = waitpid(g_procs[handleId].pid, &status, WNOHANG);
    if (r == 0) return true;
    if (r > 0) {                       /* the child is collected now: remember its exit code for wait() */
        g_procs[handleId].reaped = 1;
        g_procs[handleId].exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    }
    return false;
#endif
}

int32_t nz_proc_wait(int32_t handleId) {
    if (handleId < 0 || handleId >= NZ_MAX_PROCS || !g_procs[handleId].used) return -1;
#ifdef _WIN32
    WaitForSingleObject(g_procs[handleId].pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(g_procs[handleId].pi.hProcess, &code);
    CloseHandle(g_procs[handleId].pi.hProcess);
    CloseHandle(g_procs[handleId].pi.hThread);
    nz_proc_free_slot(handleId);
    return (int32_t)code;
#else
    int code;
    if (g_procs[handleId].reaped) {
        code = g_procs[handleId].exit_code;
    } else {
        int status = 0;
        pid_t r;
        do { r = waitpid(g_procs[handleId].pid, &status, 0); } while (r < 0 && errno == EINTR);
        code = (r > 0 && WIFEXITED(status)) ? WEXITSTATUS(status) : -1;
    }
    nz_proc_free_slot(handleId);
    return code;
#endif
}

bool nz_proc_kill(int32_t handleId) {
    if (handleId < 0 || handleId >= NZ_MAX_PROCS || !g_procs[handleId].used) return false;
#ifdef _WIN32
    BOOL ok = TerminateProcess(g_procs[handleId].pi.hProcess, 1);
    if (ok) {
        CloseHandle(g_procs[handleId].pi.hProcess);
        CloseHandle(g_procs[handleId].pi.hThread);
        nz_proc_free_slot(handleId);
    }
    return ok != 0;
#else
    if (g_procs[handleId].reaped) { nz_proc_free_slot(handleId); return false; }   /* already finished */
    pid_t pid = g_procs[handleId].pid;
    if (kill(pid, SIGTERM) != 0) return false;
    /* Reap the child (no zombie): give it ~1 s to obey SIGTERM, then SIGKILL. */
    int status = 0, done = 0;
    for (int i = 0; i < 100 && !done; ++i) {
        pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid || (r < 0 && errno != EINTR)) done = 1;
        else { struct timespec ts = { 0, 10 * 1000 * 1000 }; nanosleep(&ts, NULL); }
    }
    if (!done) { kill(pid, SIGKILL); while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {} }
    nz_proc_free_slot(handleId);
    return true;
#endif
}

/* Simple exec that captures stdout/stderr via temporary files (portable) */
int32_t nz_proc_exec(const char* cmd, NzStrArray* args, const char* workDir) {
    free(g_last_stdout); g_last_stdout = NULL;
    free(g_last_stderr); g_last_stderr = NULL;

    char outPath[256], errPath[256];
#ifdef _WIN32
    static volatile LONG nz_exec_seq = 0;
    LONG seq = InterlockedIncrement(&nz_exec_seq);
    snprintf(outPath, sizeof(outPath), "%s\\nz_out_%lu_%lu_%ld.txt", getenv("TEMP") ? getenv("TEMP") : ".", (unsigned long)GetCurrentProcessId(), (unsigned long)GetCurrentThreadId(), (long)seq);
    snprintf(errPath, sizeof(errPath), "%s\\nz_err_%lu_%lu_%ld.txt", getenv("TEMP") ? getenv("TEMP") : ".", (unsigned long)GetCurrentProcessId(), (unsigned long)GetCurrentThreadId(), (long)seq);
#else
    /* mkstemp: unique per call (several threads may exec at once) and not guessable / not a symlink target */
    const char* tmpd = getenv("TMPDIR");
    if (!tmpd || !*tmpd) tmpd = "/tmp";
    snprintf(outPath, sizeof(outPath), "%s/nz_out_XXXXXX", tmpd);
    snprintf(errPath, sizeof(errPath), "%s/nz_err_XXXXXX", tmpd);
    int fdout = mkstemp(outPath);
    int fderr = mkstemp(errPath);
    if (fdout < 0 || fderr < 0) {
        if (fdout >= 0) { close(fdout); unlink(outPath); }
        if (fderr >= 0) { close(fderr); unlink(errPath); }
        return -1;
    }
#endif

#ifdef _WIN32
    size_t total = strlen(cmd) + 3;
    if (args) for (int32_t i = 0; i < args->length; ++i) total += (args->data[i] ? strlen(args->data[i]) : 0) + 3;
    char* cmdline = (char*)malloc(total + 8);
    if (!cmdline) return -1;
    char* p = cmdline;
    *p++ = '"'; strcpy(p, cmd); p += strlen(cmd); *p++ = '"';
    if (args) {
        for (int32_t i = 0; i < args->length; ++i) {
            *p++ = ' '; *p++ = '"';
            if (args->data[i]) { strcpy(p, args->data[i]); p += strlen(args->data[i]); }
            *p++ = '"';
        }
    }
    *p = '\0';

    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    HANDLE hOut = CreateFileA(outPath, GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    HANDLE hErr = CreateFileA(errPath, GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    STARTUPINFOA si; ZeroMemory(&si, sizeof(si)); si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = hOut; si.hStdError = hErr; si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION pi; ZeroMemory(&pi, sizeof(pi));
    BOOL ok = CreateProcessA(NULL, cmdline, NULL, NULL, TRUE, 0, NULL,
                             (workDir && *workDir) ? workDir : NULL, &si, &pi);
    free(cmdline);
    if (!ok) {
        if (hOut != INVALID_HANDLE_VALUE) CloseHandle(hOut);
        if (hErr != INVALID_HANDLE_VALUE) CloseHandle(hErr);
        return -1;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
    if (hOut != INVALID_HANDLE_VALUE) CloseHandle(hOut);
    if (hErr != INVALID_HANDLE_VALUE) CloseHandle(hErr);
#else
    int argc = 1 + (args ? args->length : 0);
    char** argv = (char**)calloc((size_t)argc + 1, sizeof(char*));
    if (!argv) { close(fdout); close(fderr); unlink(outPath); unlink(errPath); return -1; }
    argv[0] = (char*)cmd;
    if (args) for (int32_t i = 0; i < args->length; ++i)
        argv[i+1] = (char*)(args->data[i] ? args->data[i] : "");
    pid_t pid = fork();
    if (pid < 0) { free(argv); close(fdout); close(fderr); unlink(outPath); unlink(errPath); return -1; }
    if (pid == 0) {
        /* child: only async-signal-safe calls from here to exec */
        if (workDir && *workDir && chdir(workDir) != 0) _exit(127);
        dup2(fdout, STDOUT_FILENO);
        dup2(fderr, STDERR_FILENO);
        close(fdout); close(fderr);
        execvp(cmd, argv);
        _exit(127);
    }
    free(argv);
    close(fdout); close(fderr);
    int status = 0;
    pid_t wr;
    do { wr = waitpid(pid, &status, 0); } while (wr < 0 && errno == EINTR);
    int code = (wr > 0 && WIFEXITED(status)) ? WEXITSTATUS(status) : -1;
#endif

    g_last_stdout = nz_rooted(nz_file_read(outPath));
    g_last_stderr = nz_rooted(nz_file_read(errPath));
    nz_remove_file(outPath);
    nz_remove_file(errPath);
    return (int32_t)code;
}

char* nz_proc_last_stdout(void) {
    return g_last_stdout ? nz_str_dup(g_last_stdout) : nz_str_dup("");
}

char* nz_proc_last_stderr(void) {
    return g_last_stderr ? nz_str_dup(g_last_stderr) : nz_str_dup("");
}

char* nz_proc_get_env(const char* key) {
    if (!key) return nz_str_dup("");
    const char* v = getenv(key);
    return nz_str_dup(v ? v : "");
}

bool nz_proc_set_env(const char* key, const char* value) {
    if (!key) return false;
#ifdef _WIN32
    return _putenv_s(key, value ? value : "") == 0;
#else
    if (!value) return unsetenv(key) == 0;
    return setenv(key, value, 1) == 0;
#endif
}

int32_t nz_proc_current_pid(void) {
#ifdef _WIN32
    return (int32_t)GetCurrentProcessId();
#else
    return (int32_t)getpid();
#endif
}

/* ================================================================
 * HTTP socket transport (blocking, simple)
 * ================================================================ */
static int g_wsa_inited = 0;

static void nz_http_ensure_wsa(void) {
#ifdef _WIN32
    if (!g_wsa_inited) {
        WSADATA wsa;
        WSAStartup(MAKEWORD(2, 2), &wsa);
        g_wsa_inited = 1;
    }
#endif
}

int32_t nz_http_listen(const char* host, int32_t port) {
    nz_http_ensure_wsa();
    if (port <= 0 || port > 65535) return -1;

#ifndef _WIN32
    /* A client that disconnects early must not kill the server on the next send(). */
    signal(SIGPIPE, SIG_IGN);
#endif

#ifdef _WIN32
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return -1;
    int yes = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char*)&yes, sizeof(yes));
#else
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return -1;
    int yes = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
#endif

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    if (!host || !*host || strcmp(host, "0.0.0.0") == 0) {
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
    } else if (strcmp(host, "127.0.0.1") == 0 || strcmp(host, "localhost") == 0) {
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    } else {
        if (inet_pton(AF_INET, host, &addr.sin_addr) != 1) {
#ifdef _WIN32
            closesocket(s);
#else
            close(s);
#endif
            return -1;
        }
    }

    if (bind(s, (struct sockaddr*)&addr, sizeof(addr)) != 0) {
#ifdef _WIN32
        closesocket(s);
#else
        close(s);
#endif
        return -1;
    }
    if (listen(s, 16) != 0) {
#ifdef _WIN32
        closesocket(s);
#else
        close(s);
#endif
        return -1;
    }
    return (int32_t)s;
}

int32_t nz_http_accept(int32_t listenFd) {
    if (listenFd < 0) return -1;
    struct sockaddr_in client;
    socklen_t len = sizeof(client);
#ifdef _WIN32
    SOCKET c = accept((SOCKET)listenFd, (struct sockaddr*)&client, &len);
    if (c == INVALID_SOCKET) return -1;
    return (int32_t)c;
#else
    int c = accept(listenFd, (struct sockaddr*)&client, &len);
    return c;
#endif
}

char* nz_http_peer_addr(int32_t connFd) {
    if (connFd < 0) return nz_str_dup("");
    struct sockaddr_in addr;
    socklen_t len = sizeof(addr);
    if (getpeername(connFd, (struct sockaddr*)&addr, &len) != 0)
        return nz_str_dup("");
    char buf[64];
    const char* p = inet_ntop(AF_INET, &addr.sin_addr, buf, sizeof(buf));
    return nz_str_dup(p ? p : "");
}

/* Case-insensitive search of "name:" at the start of a header line in [buf, buf+hdrLen). Returns the value. */
static const char* nz_http_header_value(const char* buf, size_t hdrLen, const char* name) {
    size_t nl = strlen(name);
    for (size_t i = 0; i + nl + 1 <= hdrLen; ++i) {
        if (i != 0 && buf[i - 1] != '\n') continue;
        size_t k = 0;
        while (k < nl && ((buf[i + k] | 0x20) == (name[k] | 0x20))) ++k;
        if (k == nl && buf[i + nl] == ':') {
            const char* v = buf + i + nl + 1;
            while (v < buf + hdrLen && (*v == ' ' || *v == '\t')) ++v;
            return v;
        }
    }
    return NULL;
}

static const char* nz_http_find(const char* buf, size_t len, const char* needle) {
    size_t nl = strlen(needle);
    if (nl == 0 || len < nl) return NULL;
    for (size_t i = 0; i + nl <= len; ++i) if (memcmp(buf + i, needle, nl) == 0) return buf + i;
    return NULL;
}

/* Walks a chunked body (buf[0..len) starts at the first chunk-size line). 1 = last chunk and trailers are in,
 * 0 = more data needed. A malformed size line counts as "complete": the caller must not wait for a body
 * that can never be parsed (nz_http_dechunk then stops at the same place). */
static int nz_http_chunked_complete(const char* buf, size_t len) {
    size_t i = 0;
    while (1) {
        size_t sz = 0;
        int digits = 0;
        while (i < len) {
            int c = (unsigned char)buf[i], v;
            if (c >= '0' && c <= '9') v = c - '0';
            else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
            else break;
            if (sz > (SIZE_MAX >> 5)) return 1;                         /* absurd size: stop reading */
            sz = (sz << 4) | (size_t)v; ++digits; ++i;
        }
        if (i >= len) return 0;                                         /* size line still arriving */
        if (!digits) return 1;                                          /* malformed */
        const char* eol = nz_http_find(buf + i, len - i, "\r\n");       /* chunk extensions up to CRLF */
        if (!eol) return 0;
        i = (size_t)(eol - buf) + 2;
        if (sz == 0) {                                                  /* last chunk: optional trailers, then CRLF */
            if (len - i >= 2 && buf[i] == '\r' && buf[i + 1] == '\n') return 1;
            return nz_http_find(buf + i, len - i, "\r\n\r\n") != NULL;
        }
        if (sz > len - i || len - i - sz < 2) return 0;                 /* data + CRLF not complete yet */
        i += sz + 2;
    }
}

/* Is the HTTP message in buf[0..total) complete? Headers, then Content-Length bytes or a chunked body. */
static int nz_http_message_complete(const char* buf, size_t total) {
    const char* he = nz_http_find(buf, total, "\r\n\r\n");
    if (!he) return 0;
    size_t hdrLen = (size_t)(he - buf) + 2;      /* includes the last header line's CRLF */
    size_t bodyStart = (size_t)(he - buf) + 4;
    const char* te = nz_http_header_value(buf, hdrLen, "Transfer-Encoding");
    if (te) {
        size_t rest = hdrLen - (size_t)(te - buf);
        const char* eol = nz_http_find(te, rest, "\r\n");
        size_t vl = eol ? (size_t)(eol - te) : rest;
        int chunked = 0;
        for (size_t i = 0; i + 7 <= vl; ++i) {
            size_t k = 0;
            while (k < 7 && ((te[i + k] | 0x20) == "chunked"[k])) ++k;
            if (k == 7) { chunked = 1; break; }
        }
        if (chunked) return nz_http_chunked_complete(buf + bodyStart, total - bodyStart);
    }
    const char* cl = nz_http_header_value(buf, hdrLen, "Content-Length");
    if (cl) {
        size_t n = 0;
        int digits = 0;
        while (cl < buf + hdrLen && *cl >= '0' && *cl <= '9') {
            if (n > (SIZE_MAX - 9) / 10) { n = SIZE_MAX / 2; break; }   /* absurd length: the maxBytes cap ends the read */
            n = n * 10 + (size_t)(*cl - '0'); ++cl; ++digits;
        }
        if (digits && total - bodyStart < n) return 0;
    }
    return 1;
}

char* nz_http_recv(int32_t connFd, int32_t maxBytes) {
    if (connFd < 0 || maxBytes <= 0) return nz_str_dup("");
    if (maxBytes > 4 * 1024 * 1024) maxBytes = 4 * 1024 * 1024;
    char* buf = (char*)malloc((size_t)maxBytes + 1);
    if (!buf) return nz_str_dup("");
    /* A peer that stops sending (truncated request, slow-loris) must not block the server forever. */
#ifdef _WIN32
    DWORD tmo = 15000;
    setsockopt((SOCKET)connFd, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tmo, sizeof(tmo));
#else
    struct timeval tmo = { 15, 0 };
    setsockopt(connFd, SOL_SOCKET, SO_RCVTIMEO, &tmo, sizeof(tmo));
#endif
    size_t total = 0;
    while (total < (size_t)maxBytes) {
#ifdef _WIN32
        int n = recv((SOCKET)connFd, buf + total, (int)(maxBytes - total), 0);
#else
        ssize_t n = recv(connFd, buf + total, (size_t)maxBytes - total, 0);
        if (n < 0 && errno == EINTR) continue;
#endif
        if (n <= 0) break;                       /* closed, error or timeout: return what we have */
        total += (size_t)n;
        if (nz_http_message_complete(buf, total)) break;
    }
    buf[total] = '\0';
    return buf;
}

void nz_http_send(int32_t connFd, const char* data) {
    if (connFd < 0 || !data) return;
    size_t len = strlen(data);
    size_t sent = 0;
    while (sent < len) {
#ifdef _WIN32
        int n = send(connFd, data + sent, (int)(len - sent), 0);
#else
        ssize_t n = send(connFd, data + sent, len - sent, 0);
#endif
        if (n <= 0) break;
        sent += (size_t)n;
    }
}

void nz_http_close(int32_t fd) {
    if (fd < 0) return;
#ifdef _WIN32
    closesocket((SOCKET)fd);
#else
    close(fd);
#endif
}

/* ----------------------------------------------------------------
 * HTTP client transport (outbound connect, read-until-close, dechunk)
 * ---------------------------------------------------------------- */

/* Connect to host:port (IPv4/IPv6, DNS resolved). Returns a socket fd or -1.
 * timeoutMs bounds connect(); it is also applied as send/recv timeout. */
int32_t nz_http_connect(const char* host, int32_t port, int32_t timeoutMs) {
    nz_http_ensure_wsa();
    if (!host || !*host || port <= 0 || port > 65535) return -1;
    if (timeoutMs <= 0) timeoutMs = 30000;

#ifndef _WIN32
    /* A write to a peer that already closed must fail with EPIPE, not kill us. */
    signal(SIGPIPE, SIG_IGN);
#endif

    char portStr[16];
    snprintf(portStr, sizeof(portStr), "%d", (int)port);

    struct addrinfo hints, *res = NULL, *rp;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, portStr, &hints, &res) != 0 || !res) return -1;

    int32_t result = -1;
    for (rp = res; rp != NULL; rp = rp->ai_next) {
#ifdef _WIN32
        SOCKET s = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
        if (s == INVALID_SOCKET) continue;
        u_long nb = 1;
        ioctlsocket(s, FIONBIO, &nb);
        int rc = connect(s, rp->ai_addr, (int)rp->ai_addrlen);
        int inProgress = (rc != 0 && WSAGetLastError() == WSAEWOULDBLOCK);
#else
        int s = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
        if (s < 0) continue;
        int flags = fcntl(s, F_GETFL, 0);
        fcntl(s, F_SETFL, flags | O_NONBLOCK);
        int rc = connect(s, rp->ai_addr, rp->ai_addrlen);
        int inProgress = (rc != 0 && errno == EINPROGRESS);
#endif
        int connected = (rc == 0);
        if (!connected && inProgress) {
#ifdef _WIN32
            fd_set wfds;
            FD_ZERO(&wfds);
            FD_SET(s, &wfds);
            struct timeval tv;
            tv.tv_sec = timeoutMs / 1000;
            tv.tv_usec = (timeoutMs % 1000) * 1000;
            int sel = select(0, NULL, &wfds, NULL, &tv);
#else
            /* poll, not select: FD_SET overflows the stack for descriptors >= FD_SETSIZE */
            struct pollfd pfd = { s, POLLOUT, 0 };
            int sel;
            do { sel = poll(&pfd, 1, timeoutMs); } while (sel < 0 && errno == EINTR);
#endif
            if (sel > 0) {
                int soErr = 0;
                socklen_t soLen = sizeof(soErr);
#ifdef _WIN32
                getsockopt(s, SOL_SOCKET, SO_ERROR, (char*)&soErr, &soLen);
#else
                getsockopt(s, SOL_SOCKET, SO_ERROR, &soErr, &soLen);
#endif
                connected = (soErr == 0);
            }
        }
        if (!connected) {
#ifdef _WIN32
            closesocket(s);
#else
            close(s);
#endif
            continue;
        }

        /* back to blocking mode with I/O timeouts */
#ifdef _WIN32
        nb = 0;
        ioctlsocket(s, FIONBIO, &nb);
        DWORD tmo = (DWORD)timeoutMs;
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tmo, sizeof(tmo));
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char*)&tmo, sizeof(tmo));
#else
        fcntl(s, F_SETFL, flags);
        struct timeval io;
        io.tv_sec = timeoutMs / 1000;
        io.tv_usec = (timeoutMs % 1000) * 1000;
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &io, sizeof(io));
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &io, sizeof(io));
#endif
        result = (int32_t)s;
        break;
    }
    freeaddrinfo(res);
    return result;
}

/* Read until the peer closes the connection (or maxBytes / timeout). */
char* nz_http_recv_all(int32_t connFd, int32_t maxBytes) {
    if (connFd < 0 || maxBytes <= 0) return nz_str_dup("");
    if (maxBytes > 64 * 1024 * 1024) maxBytes = 64 * 1024 * 1024;
    size_t cap = 8192, total = 0;
    char* buf = (char*)malloc(cap + 1);
    if (!buf) return nz_str_dup("");
    while (total < (size_t)maxBytes) {
        if (total == cap) {
            size_t ncap = cap * 2;
            if (ncap > (size_t)maxBytes) ncap = (size_t)maxBytes;
            char* nb = (char*)realloc(buf, ncap + 1);
            if (!nb) break;
            buf = nb;
            cap = ncap;
        }
#ifdef _WIN32
        int n = recv(connFd, buf + total, (int)(cap - total), 0);
#else
        ssize_t n = recv(connFd, buf + total, cap - total, 0);
#endif
        if (n <= 0) break;
        total += (size_t)n;
    }
    buf[total] = '\0';
    return buf;
}

/* Decode an HTTP/1.1 "Transfer-Encoding: chunked" body. Lenient with truncated input (returns what was
 * decoded), strict about the chunk-size line: hex digits only (no sign, "0x" or blanks), no overflow. */
char* nz_http_dechunk(const char* body) {
    if (!body) return nz_str_dup("");
    size_t blen = strlen(body);
    char* out = (char*)malloc(blen + 1);
    if (!out) return nz_str_dup("");
    size_t o = 0;
    const char* p = body;
    const char* limit = body + blen;
    while (p < limit) {
        size_t sz = 0;
        int digits = 0;
        while (p < limit) {
            int c = (unsigned char)*p, v;
            if (c >= '0' && c <= '9') v = c - '0';
            else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
            else break;
            if (sz > (SIZE_MAX >> 4)) { out[o] = '\0'; return out; }      /* size overflow: stop */
            sz = (sz << 4) | (size_t)v;
            ++digits; ++p;
        }
        if (!digits) break;                                              /* not a chunk-size line */
        const char* eol = nz_http_find(p, (size_t)(limit - p), "\r\n");   /* skip chunk extensions */
        if (!eol) break;
        p = eol + 2;
        if (sz == 0) break;                                              /* last chunk (trailers ignored) */
        size_t avail = (size_t)(limit - p);
        size_t take = sz < avail ? sz : avail;
        memcpy(out + o, p, take);
        o += take;
        p += take;
        if (take < sz) break;                                            /* truncated body */
        if (limit - p >= 2 && p[0] == '\r' && p[1] == '\n') p += 2;
        else break;                                                      /* chunk data not followed by CRLF: malformed */
    }
    out[o] = '\0';
    return out;
}