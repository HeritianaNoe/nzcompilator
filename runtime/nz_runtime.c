#ifndef _CRT_RAND_S
#define _CRT_RAND_S   /* rand_s(): OS random source on Windows */
#endif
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
#include <winhttp.h>
#ifdef _MSC_VER
#  pragma comment(lib, "winhttp.lib")   /* every build of this file links it (nz.net HTTPS) */
#endif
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
#include <sys/utsname.h>
#include <pwd.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <poll.h>
#include <dlfcn.h>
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

#if defined(_WIN32) && (defined(__GNUC__) || defined(__clang__))
/* NZ strings are UTF-8: show them correctly in the Windows console, then restore its code page. */
static UINT nz_saved_console_cp = 0;
static void nz_console_restore(void) { if (nz_saved_console_cp) SetConsoleOutputCP(nz_saved_console_cp); }
__attribute__((constructor)) static void nz_console_utf8(void) {
    nz_saved_console_cp = GetConsoleOutputCP();
    if (nz_saved_console_cp && SetConsoleOutputCP(CP_UTF8)) atexit(nz_console_restore);
}
#endif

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

/* Zero-filled array of a given length, for native libraries that fill it afterwards. */
NzIntArray* nz_int_array_filled(int64_t length) {
    if (length < 0 || (uint64_t)length > SIZE_MAX / sizeof(int64_t))
        nz_throw_kind("OutOfMemoryException", "invalid array length");
    NzIntArray* a = nz_int_array_new();
    if (!a) nz_throw_kind("OutOfMemoryException", "out of memory");
    if (length > 0) {
        a->data = (int64_t*)calloc((size_t)length, sizeof(int64_t));
        if (!a->data) nz_throw_kind("OutOfMemoryException", "out of memory");
        a->length = length;
        a->capacity = length;
    }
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

int64_t nz_check_divisor(int64_t d) {
    if (d == 0) nz_throw_kind("DivisionByZeroException", "division by zero");
    return d;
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

#ifdef _WIN32
static void nz_console_ensure(int input);
#endif

void nz_write_str(const char* s) {
#ifdef _WIN32
    nz_console_ensure(0);
#endif
    fprintf(stdout, "%s\n", s ? s : "null");   /* one call: lines of different threads do not mix */
    fflush(stdout);
}

void nz_write_int(int64_t v) {
#ifdef _WIN32
    nz_console_ensure(0);
#endif
    printf("%" PRId64 "\n", v);
    fflush(stdout);
}

void nz_write_double(double v) {
#ifdef _WIN32
    nz_console_ensure(0);
#endif
    printf("%.15g\n", v);
    fflush(stdout);
}

#ifdef _WIN32
static int nz_console_handle_available(DWORD id) {
    HANDLE handle = GetStdHandle(id);
    return handle && handle != INVALID_HANDLE_VALUE;
}

static void nz_console_ensure(int input) {
    int hasInput = nz_console_handle_available(STD_INPUT_HANDLE);
    int hasOutput = nz_console_handle_available(STD_OUTPUT_HANDLE);
    int hasError = nz_console_handle_available(STD_ERROR_HANDLE);
    if (input ? hasInput : hasOutput) return;

    if (!GetConsoleWindow() && !AllocConsole())
        nz_throw("ConsoleException: could not open a console");
    if (!hasInput && !freopen("CONIN$", "r", stdin))
        nz_throw("ConsoleException: could not open console input");
    if (!hasOutput && !freopen("CONOUT$", "w", stdout))
        nz_throw("ConsoleException: could not open console output");
    if (!hasError && !freopen("CONOUT$", "w", stderr))
        nz_throw("ConsoleException: could not open console error output");
}
#endif

void nz_write_bool(bool v) {
#ifdef _WIN32
    nz_console_ensure(0);
#endif
    puts(v ? "true" : "false");
    fflush(stdout);
}

void nz_write(const char* s) {
    nz_write_str(s);
}

/* Read one complete UTF-8 byte line from stdin. NULL means EOF before data. */
char* nz_read_line(void) {
#ifdef _WIN32
    nz_console_ensure(1);
#endif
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

/* Hashes for Map keys: never negative, equal for values that compare equal with `==`. */
static int64_t nz_hash_bits(uint64_t x) {
    x ^= x >> 30; x *= 0xbf58476d1ce4e5b9ULL;
    x ^= x >> 27; x *= 0x94d049bb133111ebULL;
    x ^= x >> 31;
    return (int64_t)(x >> 1);
}
int64_t nz_hash_int(int64_t v) { return nz_hash_bits((uint64_t)v); }
int64_t nz_hash_ptr(const void* p) { return nz_hash_bits((uint64_t)(uintptr_t)p); }
int64_t nz_hash_double(double d) {
    uint64_t bits;
    if (d == 0.0) d = 0.0;                 /* -0.0 == 0.0 */
    memcpy(&bits, &d, sizeof(bits));
    return nz_hash_bits(bits);
}
int64_t nz_hash_str(const char* s) {
    uint64_t h = 1469598103934665603ULL;   /* FNV-1a */
    for (; s && *s; ++s) { h ^= (unsigned char)*s; h *= 1099511628211ULL; }
    return nz_hash_bits(h);
}

/* "file:line" of the statement being run, one per thread. The generated code asks for the slot's
 * address: a thread-local variable itself cannot be imported from a Windows DLL (nz_libstd.dll). */
static NZ_TLS const char* nz_location = NULL;
const char** nz_location_slot(void) { return &nz_location; }

/* Throw an exception of the given kind (NULL or "" = deduced from the message). */
void nz_throw_kind(const char* kind, const char* msg) {
    char kbuf[96];
    if (!kind || !*kind) kind = nz_kind_of_message(msg, kbuf, sizeof(kbuf));
    if (nz_try_sp <= 0) {
        fprintf(stderr, "Uncaught exception: %s\n", msg ? msg : "(null)");
        if (nz_location) fprintf(stderr, "    at %s\n", nz_location);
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

/* Strings are UTF-8; lengths and indexes exposed to .nz count Unicode code points
 * (an invalid byte counts as one). */
static size_t nz_utf8_step(const char* p);

static int64_t nz_cp_count(const char* s, size_t bytes) {
    int64_t n = 0;
    for (size_t i = 0; i < bytes; i += nz_utf8_step(s + i)) n++;
    return n;
}

/* Byte offset of code point `index`, clamped to [0, strlen(s)]. */
static size_t nz_cp_offset(const char* s, int64_t index) {
    size_t i = 0;
    for (; index > 0 && s[i]; index--) i += nz_utf8_step(s + i);
    return i;
}

int64_t nz_str_length(const char* s) {
    return s ? nz_cp_count(s, strlen(s)) : 0;
}

char* nz_byte_left(const char* s, int64_t n) {
    if (!s) s = "";
    size_t len = strlen(s), k = n < 0 ? 0 : (uint64_t)n > len ? len : (size_t)n;
    char* out = (char*)malloc(k + 1);
    if (!out) return NULL;
    memcpy(out, s, k);
    out[k] = '\0';
    return out;
}

int64_t nz_byte_length(const char* s) {
    return s ? (int64_t)strlen(s) : 0;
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
    return nz_str_dup(s + nz_cp_offset(s, beginIndex));
}

char* nz_str_substring2(const char* s, int64_t beginIndex, int64_t endIndex) {
    if (!s) s = "";
    if (beginIndex < 0) beginIndex = 0;
    if (beginIndex > endIndex) beginIndex = endIndex;
    size_t from = nz_cp_offset(s, beginIndex);
    size_t n = nz_cp_offset(s + from, endIndex - beginIndex);
    char* out = (char*)malloc(n + 1);
    if (!out) return nz_str_dup("");
    memcpy(out, s + from, n);
    out[n] = '\0';
    return out;
}

int32_t nz_str_index_of(const char* s, const char* needle) {
    if (!s) s = "";
    if (!needle || !needle[0]) return 0;
    const char* p = strstr(s, needle);
    if (!p) return -1;
    return (int32_t)nz_cp_count(s, (size_t)(p - s));
}

int32_t nz_str_index_of_from(const char* s, const char* needle, int64_t from) {
    if (!s) s = "";
    size_t start = nz_cp_offset(s, from);
    if (!needle || !needle[0]) return (int32_t)nz_cp_count(s, start);
    const char* p = strstr(s + start, needle);
    if (!p) return -1;
    return (int32_t)nz_cp_count(s, (size_t)(p - s));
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
    if (!s) nz_throw("NumberFormatException: null string");
    while (isspace((unsigned char)*s)) ++s;
    if (!*s) nz_throw("NumberFormatException: empty number");
    char* end = NULL;
    double v = strtod(s, &end);
    if (end == s) nz_throw("NumberFormatException: invalid number");
    while (isspace((unsigned char)*end)) ++end;
    if (*end != '\0') nz_throw("NumberFormatException: invalid character in number");
    return v;
}

char* nz_str_char_at(const char* s, int64_t index) {
    if (!s || index < 0 || (uint64_t)index >= (uint64_t)nz_str_length(s))
        nz_throw_kind("ArrayOutOfBoundsException", "string index out of bounds");
    return nz_str_substring2(s, index, index + 1);
}

bool nz_parse_bool(const char* s) {
    if (!s) nz_throw("NumberFormatException: null string");
    while (isspace((unsigned char)*s)) ++s;
    if (!*s) nz_throw("NumberFormatException: empty boolean");
    /* Accept true/false case-insensitively; trim trailing space. */
    size_t n = 0;
    while (s[n] && !isspace((unsigned char)s[n])) ++n;
    char buf[16];
    if (n >= sizeof(buf)) nz_throw("NumberFormatException: invalid boolean");
    for (size_t i = 0; i < n; ++i) buf[i] = (char)tolower((unsigned char)s[i]);
    buf[n] = '\0';
    const char* end = s + n;
    while (isspace((unsigned char)*end)) ++end;
    if (*end != '\0') nz_throw("NumberFormatException: invalid boolean");
    if (strcmp(buf, "true") == 0) return true;
    if (strcmp(buf, "false") == 0) return false;
    nz_throw("NumberFormatException: invalid boolean");
    return false;
}

int64_t nz_double_to_int(double v) {
    /* Truncate toward zero, matching typical toInteger / (int) cast. */
    if (v >= (double)INT64_MAX) return INT64_MAX;
    if (v <= (double)INT64_MIN) return INT64_MIN;
    return (int64_t)v;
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

/* ----------------------------------------------------------------
 * Array algorithms: insert / reverse / sort / max / min / sum
 * ---------------------------------------------------------------- */
static void nz_check_insert(const void* a, int64_t index, int64_t length) {
    if (!a) nz_throw_kind("NullPointerException", "array is null");
    if (index < 0 || index > length)
        nz_throw_kind("ArrayOutOfBoundsException", "array insert index out of bounds");
}

/* Append first (grows the buffer), then shift the tail one slot to the right. */
void nz_int_array_insert(NzIntArray* a, int64_t index, int64_t value) {
    nz_check_insert(a, index, a ? a->length : 0);
    nz_int_array_push(a, value);
    memmove(a->data + index + 1, a->data + index, (size_t)(a->length - 1 - index) * sizeof(int64_t));
    a->data[index] = value;
}

void nz_wide_array_insert(void* p, int64_t index, int64_t bits) {
    NzWideArray* a = (NzWideArray*)p;
    nz_check_insert(a, index, a ? a->length : 0);
    nz_wide_array_push(a, bits);
    memmove(a->data + index + 1, a->data + index, (size_t)(a->length - 1 - index) * sizeof(int64_t));
    a->data[index] = bits;
}

void nz_str_array_insert(NzStrArray* a, int64_t index, const char* value) {
    nz_check_insert(a, index, a ? a->length : 0);
    nz_str_array_push(a, value);
    char* added = a->data[a->length - 1];
    memmove(a->data + index + 1, a->data + index, (size_t)(a->length - 1 - index) * sizeof(char*));
    a->data[index] = added;
}

void nz_int_array_reverse(void* p) {
    NzIntArray* a = (NzIntArray*)p;   /* wide arrays have the same layout */
    if (!a) nz_throw_kind("NullPointerException", "array is null");
    for (int64_t i = 0, j = a->length - 1; i < j; ++i, --j) {
        int64_t t = a->data[i]; a->data[i] = a->data[j]; a->data[j] = t;
    }
}

void nz_str_array_reverse(NzStrArray* a) {
    if (!a) nz_throw_kind("NullPointerException", "array is null");
    for (int64_t i = 0, j = a->length - 1; i < j; ++i, --j) {
        char* t = a->data[i]; a->data[i] = a->data[j]; a->data[j] = t;
    }
}

static double nz_bits_to_double(int64_t bits) {
    double d; memcpy(&d, &bits, sizeof d); return d;
}

static int nz_cmp_int(const void* x, const void* y) {
    int64_t a = *(const int64_t*)x, b = *(const int64_t*)y;
    return (a > b) - (a < b);
}

/* NaN sorts last, so that the order stays total. */
static int nz_cmp_double(const void* x, const void* y) {
    double a = nz_bits_to_double(*(const int64_t*)x), b = nz_bits_to_double(*(const int64_t*)y);
    if (a != a) return (b != b) ? 0 : 1;
    if (b != b) return -1;
    return (a > b) - (a < b);
}

/* Byte order = code point order for UTF-8; null strings first. */
static int nz_cmp_str(const void* x, const void* y) {
    const char* a = *(char* const*)x;
    const char* b = *(char* const*)y;
    if (!a || !b) return (a != NULL) - (b != NULL);
    return strcmp(a, b);
}

void nz_int_array_sort(NzIntArray* a) {
    if (!a) nz_throw_kind("NullPointerException", "array is null");
    if (a->length > 1) qsort(a->data, (size_t)a->length, sizeof(int64_t), nz_cmp_int);
}

void nz_double_array_sort(void* p) {
    NzWideArray* a = (NzWideArray*)p;
    if (!a) nz_throw_kind("NullPointerException", "array is null");
    if (a->length > 1) qsort(a->data, (size_t)a->length, sizeof(int64_t), nz_cmp_double);
}

void nz_str_array_sort(NzStrArray* a) {
    if (!a) nz_throw_kind("NullPointerException", "array is null");
    if (a->length > 1) qsort(a->data, (size_t)a->length, sizeof(char*), nz_cmp_str);
}

static void nz_check_not_empty(const void* a, int64_t length) {
    if (!a) nz_throw_kind("NullPointerException", "array is null");
    if (length == 0) nz_throw_kind("NoSuchElementException", "max() / min() of an empty array");
}

int64_t nz_int_array_max(NzIntArray* a) {
    nz_check_not_empty(a, a ? a->length : 0);
    int64_t r = a->data[0];
    for (int64_t i = 1; i < a->length; ++i) if (a->data[i] > r) r = a->data[i];
    return r;
}

int64_t nz_int_array_min(NzIntArray* a) {
    nz_check_not_empty(a, a ? a->length : 0);
    int64_t r = a->data[0];
    for (int64_t i = 1; i < a->length; ++i) if (a->data[i] < r) r = a->data[i];
    return r;
}

/* Wraps around on overflow, like the int + of NZ (unsigned: no undefined behaviour in C). */
int64_t nz_int_array_sum(NzIntArray* a) {
    if (!a) nz_throw_kind("NullPointerException", "array is null");
    uint64_t s = 0;
    for (int64_t i = 0; i < a->length; ++i) s += (uint64_t)a->data[i];
    return (int64_t)s;
}

/* A NaN element makes max() / min() NaN. */
static double nz_double_extreme(void* p, int wantMax) {
    NzWideArray* a = (NzWideArray*)p;
    nz_check_not_empty(a, a ? a->length : 0);
    double r = nz_bits_to_double(a->data[0]);
    for (int64_t i = 1; i < a->length; ++i) {
        double v = nz_bits_to_double(a->data[i]);
        if (v != v || (wantMax ? v > r : v < r)) r = v;
    }
    return r;
}
double nz_double_array_max(void* p) { return nz_double_extreme(p, 1); }
double nz_double_array_min(void* p) { return nz_double_extreme(p, 0); }

double nz_double_array_sum(void* p) {
    NzWideArray* a = (NzWideArray*)p;
    if (!a) nz_throw_kind("NullPointerException", "array is null");
    double s = 0.0;
    for (int64_t i = 0; i < a->length; ++i) s += nz_bits_to_double(a->data[i]);
    return s;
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
    volatile int32_t errSeen;   /* Future.get() took over the failure */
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
#if defined(NZ_GC) && !defined(_WIN32)
static NZ_TLS char nz_signal_stack[65536];   /* the handler cannot use the exhausted stack */
static void nz_on_crash(int sig) {
    static const char msg[] = "nz: fatal: segmentation fault (most likely stack overflow: recursion too deep)\n";
    ssize_t ignored = write(STDERR_FILENO, msg, sizeof(msg) - 1);
    (void)ignored;
    _exit(128 + sig);
}
static void nz_install_crash_handler(void) {
    stack_t ss; memset(&ss, 0, sizeof(ss));
    ss.ss_sp = nz_signal_stack; ss.ss_size = sizeof(nz_signal_stack);
    sigaltstack(&ss, NULL);                  /* per thread */
    struct sigaction sa; memset(&sa, 0, sizeof(sa));
    sa.sa_handler = nz_on_crash; sa.sa_flags = SA_ONSTACK;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGSEGV, &sa, NULL);
    sigaction(SIGBUS, &sa, NULL);
}
#else
static void nz_install_crash_handler(void) {}
#endif

static volatile int32_t nz_unhandled = 0;   /* failed threads nobody has handled */

static void nz_thread_run(NzThread* t) {
    nz_install_crash_handler();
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
            nz_atomic_add32(&nz_unhandled, 1);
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

static NzThread* nz_thread_allocate(void (*entry)(void*), void* args) {
    NzThread* t = (NzThread*)calloc(1, sizeof(NzThread));
    if (!t) return NULL;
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

void* nz_thread_new(void (*entry)(void*), void* args) {
    NzThread* t = nz_thread_allocate(entry, args);
    if (!t) nz_throw("ThreadException: out of memory");
    return t;
}

static int nz_thread_start_internal(NzThread* t) {
    /* atomic: two threads calling start() at once must not both create a thread */
    if (!nz_atomic_cas32((volatile int32_t*)&t->started, 0, 1))
        return -1;
#ifdef _WIN32
    InterlockedIncrement(&nz_running);
    HANDLE h = CreateThread(NULL, 0, nz_thread_main, t, 0, NULL);
    if (!h) {
        InterlockedDecrement(&nz_running);
        nz_atomic_cas32((volatile int32_t*)&t->started, 1, 0);
        return 0;
    }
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
        nz_atomic_cas32((volatile int32_t*)&t->started, 1, 0);
        return 0;
    }
    pthread_detach(id);
#endif
    return 1;
}

void nz_thread_start(void* p) {
    NzThread* t = (NzThread*)p;
    nz_check_object(t);
    int status = nz_thread_start_internal(t);
    if (status < 0) nz_throw("ThreadException: thread already started");
    if (status == 0) nz_throw("ThreadException: cannot start thread");
}

static void nz_thread_dispose(NzThread* t) {
    if (!t) return;
#ifndef _WIN32
    pthread_cond_destroy(&t->done);
    pthread_mutex_destroy(&t->mutex);
#endif
    free(t);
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

static void nz_thread_pool_shutdown_all(void);

/* End of main(): wait for the threads, then report failure if one of them died unnoticed. */
void nz_main_finish(void) {
    nz_thread_pool_shutdown_all();
    nz_threads_wait_all();
    if (nz_atomic_load32(&nz_unhandled) > 0) exit(1);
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
    nz_install_crash_handler();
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
    if (t->errKind && nz_atomic_cas32(&t->errSeen, 0, 1)) nz_atomic_add32(&nz_unhandled, -1);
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

typedef struct NzThreadPoolTask {
    void (*entry)(void*);
    void* args;
    struct NzThreadPoolTask* next;
} NzThreadPoolTask;

typedef struct NzThreadPool {
    int32_t workerCount;
    int32_t active;
    int32_t stopping;
    int32_t shutdownStarted;
    int32_t shutdownComplete;
    volatile int32_t apiState;
    int32_t errorCount;
    volatile int32_t errorClaimed;
    char* errorKind;
    char* errorMessage;
    NzThread** workers;
    NzThreadPoolTask* head;
    NzThreadPoolTask* tail;
    struct NzThreadPool* next;
#ifdef _WIN32
    SRWLOCK mutex;
    CONDITION_VARIABLE workAvailable;
    CONDITION_VARIABLE idle;
#else
    pthread_mutex_t mutex;
    pthread_cond_t workAvailable;
    pthread_cond_t idle;
#endif
} NzThreadPool;

#ifdef _WIN32
static SRWLOCK nz_pool_registry_mutex = SRWLOCK_INIT;
#else
static pthread_mutex_t nz_pool_registry_mutex = PTHREAD_MUTEX_INITIALIZER;
#endif
static NzThreadPool* nz_pool_registry = NULL;
static int32_t nz_pool_registry_closing = 0;
static NZ_TLS NzThreadPool* nz_current_pool = NULL;

static void nz_pool_registry_lock(void) {
#ifdef _WIN32
    AcquireSRWLockExclusive(&nz_pool_registry_mutex);
#else
    pthread_mutex_lock(&nz_pool_registry_mutex);
#endif
}

static void nz_pool_registry_unlock(void) {
#ifdef _WIN32
    ReleaseSRWLockExclusive(&nz_pool_registry_mutex);
#else
    pthread_mutex_unlock(&nz_pool_registry_mutex);
#endif
}

static void nz_pool_lock(NzThreadPool* pool) {
#ifdef _WIN32
    AcquireSRWLockExclusive(&pool->mutex);
#else
    pthread_mutex_lock(&pool->mutex);
#endif
}

static void nz_pool_unlock(NzThreadPool* pool) {
#ifdef _WIN32
    ReleaseSRWLockExclusive(&pool->mutex);
#else
    pthread_mutex_unlock(&pool->mutex);
#endif
}

static void nz_pool_signal_work(NzThreadPool* pool) {
#ifdef _WIN32
    WakeConditionVariable(&pool->workAvailable);
#else
    pthread_cond_signal(&pool->workAvailable);
#endif
}

static void nz_pool_broadcast_work(NzThreadPool* pool) {
#ifdef _WIN32
    WakeAllConditionVariable(&pool->workAvailable);
#else
    pthread_cond_broadcast(&pool->workAvailable);
#endif
}

static void nz_pool_wait_work(NzThreadPool* pool) {
#ifdef _WIN32
    SleepConditionVariableSRW(&pool->workAvailable, &pool->mutex, INFINITE, 0);
#else
    pthread_cond_wait(&pool->workAvailable, &pool->mutex);
#endif
}

static void nz_pool_broadcast_idle(NzThreadPool* pool) {
#ifdef _WIN32
    WakeAllConditionVariable(&pool->idle);
#else
    pthread_cond_broadcast(&pool->idle);
#endif
}

static void nz_pool_wait_idle(NzThreadPool* pool) {
#ifdef _WIN32
    SleepConditionVariableSRW(&pool->idle, &pool->mutex, INFINITE, 0);
#else
    pthread_cond_wait(&pool->idle, &pool->mutex);
#endif
}

static void nz_pool_destroy_sync(NzThreadPool* pool) {
#ifndef _WIN32
    pthread_cond_destroy(&pool->idle);
    pthread_cond_destroy(&pool->workAvailable);
    pthread_mutex_destroy(&pool->mutex);
#else
    (void)pool;
#endif
}

static void nz_pool_unregister(NzThreadPool* pool) {
    nz_pool_registry_lock();
    if (nz_pool_registry_closing) {
        nz_pool_registry_unlock();
        return;
    }
    NzThreadPool** current = &nz_pool_registry;
    while (*current && *current != pool) current = &(*current)->next;
    if (*current == pool) {
        *current = pool->next;
        pool->next = NULL;
    }
    nz_pool_registry_unlock();
}

static int nz_pool_init_sync(NzThreadPool* pool) {
#ifdef _WIN32
    InitializeSRWLock(&pool->mutex);
    InitializeConditionVariable(&pool->workAvailable);
    InitializeConditionVariable(&pool->idle);
    return 1;
#else
    if (pthread_mutex_init(&pool->mutex, NULL) != 0) return 0;
    if (pthread_cond_init(&pool->workAvailable, NULL) != 0) {
        pthread_mutex_destroy(&pool->mutex);
        return 0;
    }
    if (pthread_cond_init(&pool->idle, NULL) != 0) {
        pthread_cond_destroy(&pool->workAvailable);
        pthread_mutex_destroy(&pool->mutex);
        return 0;
    }
    return 1;
#endif
}

static void nz_pool_capture_task_error(NzThreadPool* pool) {
    const char* kind = nz_caught_kind();
    const char* message = nz_caught_message();
    char* kindCopy = nz_str_dup(kind ? kind : "Exception");
    char* messageCopy = nz_str_dup(message ? message : "(null)");
    nz_try_end();
    nz_pool_lock(pool);
    if (!pool->errorKind) {
        pool->errorKind = kindCopy;
        pool->errorMessage = messageCopy;
        nz_atomic_cas32(&pool->errorClaimed, 1, 0);
    } else {
        free(kindCopy);
        free(messageCopy);
    }
    pool->errorCount++;
    nz_atomic_add32(&nz_unhandled, 1);
    nz_pool_unlock(pool);
}

static void nz_pool_run_task(NzThreadPool* pool, NzThreadPoolTask* task) {
    jmp_buf* env = (jmp_buf*)nz_try_push();
#ifdef _WIN32
    if (setjmp(*env) == 0) {
#else
    if (_setjmp(*env) == 0) {
#endif
        task->entry(task->args);
        nz_try_end();
    } else {
        nz_pool_capture_task_error(pool);
    }
}

static void nz_thread_pool_worker(void* args) {
    NzThreadPool* pool = (NzThreadPool*)args;
    nz_current_pool = pool;
    for (;;) {
        nz_pool_lock(pool);
        while (!pool->head && !pool->stopping) nz_pool_wait_work(pool);
        if (!pool->head && pool->stopping) {
            nz_pool_unlock(pool);
            break;
        }
        NzThreadPoolTask* task = pool->head;
        pool->head = task->next;
        if (!pool->head) pool->tail = NULL;
        pool->active++;
        nz_pool_unlock(pool);

        nz_pool_run_task(pool, task);
        free(task->args);
        free(task);

        nz_pool_lock(pool);
        pool->active--;
        if (!pool->head && pool->active == 0) nz_pool_broadcast_idle(pool);
        nz_pool_unlock(pool);
    }
    nz_current_pool = NULL;
}

static void nz_pool_close(NzThreadPool* pool) {
    if (nz_atomic_load32(&pool->shutdownComplete)) return;
    if (!nz_atomic_cas32(&pool->shutdownStarted, 0, 1)) {
        while (!nz_atomic_load32(&pool->shutdownComplete)) nz_thread_sleep(1);
        return;
    }
    nz_atomic_add32(&pool->apiState, INT32_MIN);
    nz_pool_lock(pool);
    pool->stopping = 1;
    nz_pool_broadcast_work(pool);
    nz_pool_unlock(pool);

    for (int32_t i = 0; i < pool->workerCount; ++i) {
        if (pool->workers[i] && pool->workers[i]->started)
            nz_thread_wait(pool->workers[i]);
    }
    for (int32_t i = 0; i < pool->workerCount; ++i) {
        if (pool->workers[i]) {
            nz_thread_dispose(pool->workers[i]);
            pool->workers[i] = NULL;
        }
    }
    while ((nz_atomic_load32(&pool->apiState) & INT32_MAX) != 0) nz_thread_sleep(1);

    NzThreadPoolTask* task = pool->head;
    while (task) {
        NzThreadPoolTask* next = task->next;
        free(task);
        task = next;
    }
    pool->head = pool->tail = NULL;
    free(pool->workers);
    pool->workers = NULL;
    nz_pool_destroy_sync(pool);
    nz_atomic_cas32(&pool->shutdownComplete, 0, 1);
    nz_pool_unregister(pool);
}

static int nz_pool_take_task_errors(NzThreadPool* pool, const char** kind, const char** message) {
    if (!nz_atomic_load32(&pool->shutdownComplete)) nz_pool_lock(pool);
    if (pool->errorCount <= 0 || !nz_atomic_cas32(&pool->errorClaimed, 0, 1)) {
        if (!nz_atomic_load32(&pool->shutdownComplete)) nz_pool_unlock(pool);
        return 0;
    }
    int32_t count = pool->errorCount;
    *kind = pool->errorKind ? pool->errorKind : "Exception";
    *message = pool->errorMessage ? pool->errorMessage : "(null)";
    pool->errorCount = 0;
    pool->errorKind = NULL;
    pool->errorMessage = NULL;
    if (!nz_atomic_load32(&pool->shutdownComplete)) nz_pool_unlock(pool);
    nz_atomic_add32(&nz_unhandled, -count);
    return 1;
}

static int nz_pool_api_enter(NzThreadPool* pool) {
    int32_t state = nz_atomic_load32(&pool->apiState);
    for (;;) {
        if (state < 0 || state == INT32_MAX) return 0;
        if (nz_atomic_cas32(&pool->apiState, state, state + 1)) return 1;
        state = nz_atomic_load32(&pool->apiState);
    }
}

static void nz_pool_api_leave(NzThreadPool* pool) {
    nz_atomic_add32(&pool->apiState, -1);
}

static void nz_thread_pool_shutdown_all(void) {
    nz_pool_registry_lock();
    nz_pool_registry_closing = 1;
    NzThreadPool* pool = nz_pool_registry;
    nz_pool_registry_unlock();
    for (; pool; pool = pool->next) {
        nz_pool_close(pool);
        if (pool->errorCount > 0 && !nz_atomic_load32(&pool->errorClaimed)) {
            if (pool->errorMessage && pool->errorKind &&
                strncmp(pool->errorMessage, pool->errorKind, strlen(pool->errorKind)) == 0)
                fprintf(stderr, "ThreadPool task exception: %s\n", pool->errorMessage);
            else
                fprintf(stderr, "ThreadPool task exception: %s: %s\n",
                        pool->errorKind ? pool->errorKind : "Exception",
                        pool->errorMessage ? pool->errorMessage : "(null)");
        }
    }
}

void* nz_thread_pool_new(int32_t workers) {
    if (workers <= 0) nz_throw("ThreadPoolException: worker count must be positive");
    NzThreadPool* pool = (NzThreadPool*)calloc(1, sizeof(NzThreadPool));
    if (!pool) nz_throw("ThreadPoolException: out of memory");
    pool->workerCount = workers;
    if (!nz_pool_init_sync(pool)) {
        free(pool);
        nz_throw("ThreadPoolException: cannot initialize synchronization primitives");
    }
    pool->workers = (NzThread**)calloc((size_t)workers, sizeof(NzThread*));
    if (!pool->workers) {
        nz_pool_destroy_sync(pool);
        free(pool);
        nz_throw("ThreadPoolException: out of memory");
    }
    for (int32_t i = 0; i < workers; ++i) {
        pool->workers[i] = nz_thread_allocate(nz_thread_pool_worker, pool);
        if (!pool->workers[i]) {
            for (int32_t j = 0; j < i; ++j) nz_thread_dispose(pool->workers[j]);
            free(pool->workers);
            nz_pool_destroy_sync(pool);
            free(pool);
            nz_throw("ThreadPoolException: out of memory");
        }
    }

    nz_pool_registry_lock();
    if (nz_pool_registry_closing) {
        nz_pool_registry_unlock();
        for (int32_t i = 0; i < workers; ++i) nz_thread_dispose(pool->workers[i]);
        free(pool->workers);
        nz_pool_destroy_sync(pool);
        free(pool);
        nz_throw("ThreadPoolException: runtime is shutting down");
    }
    pool->next = nz_pool_registry;
    nz_pool_registry = pool;
    int32_t started = 0;
    for (; started < workers; ++started) {
        if (nz_thread_start_internal(pool->workers[started]) != 1) break;
    }
    if (started != workers) {
        nz_pool_lock(pool);
        pool->stopping = 1;
        nz_pool_broadcast_work(pool);
        nz_pool_unlock(pool);
        for (int32_t i = 0; i < started; ++i) nz_thread_wait(pool->workers[i]);
        for (int32_t i = 0; i < workers; ++i) nz_thread_dispose(pool->workers[i]);
        free(pool->workers);
        nz_pool_destroy_sync(pool);
        nz_pool_registry = pool->next;
        nz_pool_registry_unlock();
        free(pool);
        nz_throw("ThreadPoolException: cannot start worker thread");
    }
    nz_pool_registry_unlock();
    return pool;
}

void nz_thread_pool_submit(void* p, void (*entry)(void*), void* args) {
    NzThreadPool* pool = (NzThreadPool*)p;
    nz_check_object(pool);
    if (!entry) nz_throw("ThreadPoolException: task function is null");
    if (!nz_pool_api_enter(pool))
        nz_throw("ThreadPoolException: pool is shut down");
    NzThreadPoolTask* task = (NzThreadPoolTask*)calloc(1, sizeof(NzThreadPoolTask));
    if (!task) {
        nz_pool_api_leave(pool);
        nz_throw("ThreadPoolException: out of memory");
    }
    task->entry = entry;
    task->args = args;
    nz_pool_lock(pool);
    if (pool->stopping) {
        nz_pool_unlock(pool);
        free(task);
        nz_pool_api_leave(pool);
        nz_throw("ThreadPoolException: pool is shut down");
    }
    if (pool->tail) pool->tail->next = task;
    else pool->head = task;
    pool->tail = task;
    if (pool->errorCount == 0) nz_atomic_cas32(&pool->errorClaimed, 1, 0);
    nz_pool_signal_work(pool);
    nz_pool_unlock(pool);
    nz_pool_api_leave(pool);
}

void nz_thread_pool_wait(void* p) {
    NzThreadPool* pool = (NzThreadPool*)p;
    nz_check_object(pool);
    if (nz_current_pool == pool)
        nz_throw("ThreadPoolException: a pool task cannot wait for its own pool");
    const char* errorKind = NULL;
    const char* errorMessage = NULL;
    if (nz_pool_api_enter(pool)) {
        nz_pool_lock(pool);
        while (pool->head || pool->active > 0) nz_pool_wait_idle(pool);
        nz_pool_unlock(pool);
        int hasErrors = nz_pool_take_task_errors(pool, &errorKind, &errorMessage);
        nz_pool_api_leave(pool);
        if (hasErrors) nz_throw_kind(errorKind, errorMessage);
    } else {
        while (!nz_atomic_load32(&pool->shutdownComplete)) nz_thread_sleep(1);
        if (nz_pool_take_task_errors(pool, &errorKind, &errorMessage))
            nz_throw_kind(errorKind, errorMessage);
    }
}

void nz_thread_pool_shutdown(void* p) {
    NzThreadPool* pool = (NzThreadPool*)p;
    nz_check_object(pool);
    if (nz_current_pool == pool)
        nz_throw("ThreadPoolException: a pool task cannot shut down its own pool");
    nz_pool_close(pool);
    const char* errorKind = NULL;
    const char* errorMessage = NULL;
    if (nz_pool_take_task_errors(pool, &errorKind, &errorMessage))
        nz_throw_kind(errorKind, errorMessage);
}

int32_t nz_thread_pool_size(void* p) {
    NzThreadPool* pool = (NzThreadPool*)p;
    nz_check_object(pool);
    return pool->workerCount;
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

/* ---- CSV (RFC 4180): linear tokenizer and writer for nz.io.csv ----------- */
static void nz_csv_emit(NzStrArray* out, char tag, char* buf, size_t len) {
    buf[0] = tag;                                  /* buf[0] is reserved for the tag */
    buf[len + 1] = '\0';
    nz_str_array_push(out, buf);
}

NzStrArray* nz_csv_tokenize(const char* text, const char* delim) {
    NzStrArray* out = nz_str_array_new();
    if (!text) text = "";
    const char d = delim && delim[0] ? delim[0] : ',';
    if ((unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF)
        text += 3;                                 /* UTF-8 BOM, written by Excel */
    if (!*text) return out;
    char* buf = (char*)malloc(strlen(text) + 2);
    if (!buf) nz_throw_kind("OutOfMemoryException", "out of memory");
    const char* p = text;
    long line = 1;
    for (;;) {
        size_t n = 0;
        if (*p == '"') {
            const long opened = line;
            ++p;
            for (;;) {
                if (!*p) {
                    char msg[96];
                    snprintf(msg, sizeof msg, "Eunterminated quoted field starting at line %ld", opened);
                    nz_str_array_push(out, msg);
                    free(buf);
                    return out;
                }
                if (*p == '"') {
                    if (p[1] == '"') { buf[1 + n++] = '"'; p += 2; continue; }
                    ++p;
                    break;
                }
                if (*p == '\n' || (*p == '\r' && p[1] != '\n')) ++line;
                buf[1 + n++] = *p++;
            }
            if (*p && *p != d && *p != '\r' && *p != '\n') {
                char msg[96];
                snprintf(msg, sizeof msg, "Eunexpected text after closing quote at line %ld", line);
                nz_str_array_push(out, msg);
                free(buf);
                return out;
            }
        } else {
            while (*p && *p != d && *p != '\r' && *p != '\n') buf[1 + n++] = *p++;
        }
        nz_csv_emit(out, 'F', buf, n);
        if (*p == d) { ++p; continue; }            /* another field, possibly empty */
        nz_str_array_push(out, "R");
        if (*p == '\r' && p[1] == '\n') p += 2;
        else if (*p) ++p;
        ++line;
        if (!*p) break;                            /* a final newline adds no row */
    }
    free(buf);
    return out;
}

char* nz_csv_format(NzStrArray* tokens, const char* delim) {
    const char d = delim && delim[0] ? delim[0] : ',';
    size_t total = 1;
    for (int64_t i = 0; tokens && i < tokens->length; ++i)
        total += tokens->data[i] ? strlen(tokens->data[i]) * 2 + 3 : 3;
    char* out = (char*)malloc(total);
    if (!out) nz_throw_kind("OutOfMemoryException", "out of memory");
    size_t n = 0;
    int first = 1;
    for (int64_t i = 0; tokens && i < tokens->length; ++i) {
        const char* t = tokens->data[i] ? tokens->data[i] : "F";
        if (t[0] == 'R') { out[n++] = '\r'; out[n++] = '\n'; first = 1; continue; }
        const char* v = t + 1;
        int quote = strchr(v, d) || strchr(v, '"') || strchr(v, '\r') || strchr(v, '\n') ||
                    v[0] == ' ' || (v[0] && v[strlen(v) - 1] == ' ') ||
                    (first && (unsigned char)v[0] == 0xEF);
        if (!first) out[n++] = d;
        first = 0;
        if (quote) out[n++] = '"';
        for (; *v; ++v) {
            if (*v == '"') out[n++] = '"';
            out[n++] = *v;
        }
        if (quote) out[n++] = '"';
    }
    out[n] = '\0';
    return out;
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

/* Pads s with whole characters of `pad`, repeated, up to `width` characters. */
static char* nz_pad(const char* s, int64_t width, const char* pad, bool left) {
    if (!s) s = "";
    if (!pad || !pad[0]) pad = " ";
    int64_t len = nz_str_length(s);
    if (width <= len) return nz_str_dup(s);
    if (width > INT32_MAX) nz_throw("OutOfMemoryException: padded string would be too long");
    size_t need = (size_t)(width - len), slen = strlen(s), plen = strlen(pad);
    char* out = (char*)malloc(slen + need * 4 + 1);
    if (!out) return nz_str_dup(s);
    char* fill = left ? out : out + slen;
    size_t w = 0;
    for (size_t i = 0; need > 0; need--) {
        size_t step = nz_utf8_step(pad + i);
        memcpy(fill + w, pad + i, step);
        w += step;
        i += step;
        if (i >= plen) i = 0;
    }
    memcpy(left ? out + w : out, s, slen);
    out[slen + w] = '\0';
    return out;
}

char* nz_str_pad_left(const char* s, int64_t width, const char* pad) {
    return nz_pad(s, width, pad, true);
}

char* nz_str_pad_right(const char* s, int64_t width, const char* pad) {
    return nz_pad(s, width, pad, false);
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

char* nz_str_left(const char* s, int64_t n) {
    if (!s) s = "";
    return nz_str_substring2(s, 0, n < 0 ? 0 : n);
}

char* nz_str_right(const char* s, int64_t n) {
    if (!s) s = "";
    if (n <= 0) return nz_str_dup("");
    int64_t len = nz_str_length(s);
    return nz_str_dup(n >= len ? s : s + nz_cp_offset(s, len - n));
}

/* Bytes of the UTF-8 sequence starting at p (1 for ASCII or an invalid byte). */
static size_t nz_utf8_step(const char* p) {
    size_t n = 1;
    if (((unsigned char)p[0] & 0xC0) == 0xC0)
        while (n < 4 && ((unsigned char)p[n] & 0xC0) == 0x80) n++;
    return n;
}

char* nz_str_reverse(const char* s) {
    if (!s) s = "";
    size_t len = strlen(s);
    char* out = (char*)malloc(len + 1);
    if (!out) return nz_str_dup("");
    for (size_t i = 0, n; i < len; i += n) {
        n = nz_utf8_step(s + i);
        memcpy(out + len - i - n, s + i, n);
    }
    out[len] = '\0';
    return out;
}

NzStrArray* nz_str_to_char(const char* s) {
    if (!s) s = "";
    NzStrArray* a = nz_str_array_new();
    for (size_t n; *s; s += n) {
        char buf[5] = {0};
        n = nz_utf8_step(s);
        memcpy(buf, s, n);
        nz_str_array_push(a, buf);
    }
    return a;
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

char* nz_user_name(void) {
#ifdef _WIN32
    wchar_t wide[257];
    DWORD length = (DWORD)(sizeof(wide) / sizeof(wide[0]));
    if (!GetUserNameW(wide, &length)) {
        nz_throw("SystemException: could not determine user name");
        return NULL;
    }
    int bytes = WideCharToMultiByte(CP_UTF8, 0, wide, -1, NULL, 0, NULL, NULL);
    if (bytes <= 0) {
        nz_throw("SystemException: could not encode user name as UTF-8");
        return NULL;
    }
    char* name = (char*)malloc((size_t)bytes);
    if (!name) {
        nz_throw("OutOfMemoryException: could not allocate user name");
        return NULL;
    }
    if (!WideCharToMultiByte(CP_UTF8, 0, wide, -1, name, bytes, NULL, NULL)) {
        free(name);
        nz_throw("SystemException: could not encode user name as UTF-8");
        return NULL;
    }
    return name;
#else
    struct passwd* user = getpwuid(geteuid());
    if (user && user->pw_name) return nz_str_dup(user->pw_name);
    const char* name = getenv("USER");
    if (name && *name) return nz_str_dup(name);
    nz_throw("SystemException: could not determine user name");
    return NULL;
#endif
}

#ifdef _WIN32
static int nz_windows_version(OSVERSIONINFOW* info) {
    typedef LONG (WINAPI *NzRtlGetVersion)(OSVERSIONINFOW*);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    NzRtlGetVersion getVersion = ntdll
        ? (NzRtlGetVersion)(void*)GetProcAddress(ntdll, "RtlGetVersion")
        : NULL;
    if (!getVersion) return 0;
    memset(info, 0, sizeof(*info));
    info->dwOSVersionInfoSize = sizeof(*info);
    return getVersion(info) == 0;
}
#endif

char* nz_platform_operating_system(void) {
#ifdef _WIN32
    OSVERSIONINFOW info;
    if (!nz_windows_version(&info)) {
        nz_throw("SystemException: could not determine Windows version");
        return NULL;
    }
    if (info.dwMajorVersion == 10 && info.dwBuildNumber >= 22000)
        return nz_str_dup("Windows 11");
    if (info.dwMajorVersion == 10) return nz_str_dup("Windows 10");
    char name[64];
    snprintf(name, sizeof(name), "Windows %lu", (unsigned long)info.dwMajorVersion);
    return nz_str_dup(name);
#elif defined(__APPLE__)
    return nz_str_dup("macOS");
#elif defined(__linux__)
    return nz_str_dup("Linux");
#else
    return nz_str_dup("Unknown");
#endif
}

char* nz_platform_operating_system_version(void) {
#ifdef _WIN32
    OSVERSIONINFOW info;
    if (!nz_windows_version(&info)) {
        nz_throw("SystemException: could not determine Windows version");
        return NULL;
    }
    char version[32];
    snprintf(version, sizeof(version), "%lu.%lu",
             (unsigned long)info.dwMajorVersion, (unsigned long)info.dwMinorVersion);
    return nz_str_dup(version);
#else
    struct utsname info;
    if (uname(&info) != 0) {
        nz_throw("SystemException: could not determine operating-system version");
        return NULL;
    }
    return nz_str_dup(info.release);
#endif
}

bool nz_platform_is_windows(void) {
#ifdef _WIN32
    return true;
#else
    return false;
#endif
}

bool nz_platform_is_linux(void) {
#if defined(__linux__)
    return true;
#else
    return false;
#endif
}

bool nz_platform_is_macos(void) {
#if defined(__APPLE__)
    return true;
#else
    return false;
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

/* Append one argument quoted as the Microsoft C runtime parses it. out needs 2*strlen(a)+3 bytes. */
static char* nz_win_quote(char* out, const char* a) {
    size_t slashes = 0;
    *out++ = '"';
    for (; a && *a; ++a) {
        if (*a == '\\') { ++slashes; *out++ = '\\'; continue; }
        if (*a == '"') {                       /* double the backslashes before it, then escape it */
            for (size_t i = 0; i <= slashes; ++i) *out++ = '\\';
        }
        slashes = 0;
        *out++ = *a;
    }
    for (size_t i = 0; i < slashes; ++i) *out++ = '\\';   /* before the closing quote */
    *out++ = '"';
    return out;
}

char* nz_win_cmdline(const char* cmd, NzStrArray* args) {
    size_t total = 2 * strlen(cmd) + 4;
    if (args) for (int32_t i = 0; i < args->length; ++i) total += (args->data[i] ? 2 * strlen(args->data[i]) : 0) + 4;
    char* line = (char*)malloc(total);
    if (!line) return NULL;
    char* p = nz_win_quote(line, cmd);
    if (args) for (int32_t i = 0; i < args->length; ++i) { *p++ = ' '; p = nz_win_quote(p, args->data[i]); }
    *p = '\0';
    return line;
}

int32_t nz_proc_spawn(const char* cmd, NzStrArray* args, const char* workDir) {
    if (!cmd || !*cmd) return -1;
    int id = nz_proc_alloc();
    if (id < 0) return -1;

#ifdef _WIN32
    char* cmdline = nz_win_cmdline(cmd, args);
    if (!cmdline) { nz_proc_free_slot(id); return -1; }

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
    char* cmdline = nz_win_cmdline(cmd, args);
    if (!cmdline) return -1;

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

int32_t nz_http_recv_deadline_ms = 15000;
static int64_t nz_monotonic_ms(void) {
#ifdef _WIN32
    return (int64_t)GetTickCount64();
#else
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
#endif
}

char* nz_http_recv(int32_t connFd, int32_t maxBytes) {
    if (connFd < 0 || maxBytes <= 0) return nz_str_dup("");
    if (maxBytes > 4 * 1024 * 1024) maxBytes = 4 * 1024 * 1024;
    char* buf = (char*)malloc((size_t)maxBytes + 1);
    if (!buf) return nz_str_dup("");
    /* The deadline covers the whole request: a peer sending one byte at a time cannot extend it. */
    const int64_t deadline = nz_monotonic_ms() + nz_http_recv_deadline_ms;
    size_t total = 0;
    while (total < (size_t)maxBytes) {
        const int64_t left = deadline - nz_monotonic_ms();
        if (left <= 0) break;
#ifdef _WIN32
        DWORD tmo = (DWORD)left;
        setsockopt((SOCKET)connFd, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tmo, sizeof(tmo));
        int n = recv((SOCKET)connFd, buf + total, (int)(maxBytes - total), 0);
#else
        struct timeval tmo = { (time_t)(left / 1000), (suseconds_t)((left % 1000) * 1000) };
        setsockopt(connFd, SOL_SOCKET, SO_RCVTIMEO, &tmo, sizeof(tmo));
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
/* ================================================================
 * Cryptographic primitives: OS random bytes, SHA-256, HMAC, PBKDF2
 * ================================================================ */
typedef struct { uint32_t h[8]; uint64_t len; uint8_t buf[64]; size_t n; } NzSha;

static uint32_t nz_ror(uint32_t x, int c) { return (x >> c) | (x << (32 - c)); }

static void nz_sha_block(NzSha* s, const uint8_t* p) {
    static const uint32_t K[64] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2 };
    uint32_t w[64], v[8];
    for (int i = 0; i < 16; ++i)
        w[i] = (uint32_t)p[4*i] << 24 | (uint32_t)p[4*i+1] << 16 | (uint32_t)p[4*i+2] << 8 | p[4*i+3];
    for (int i = 16; i < 64; ++i) {
        uint32_t a = nz_ror(w[i-15], 7) ^ nz_ror(w[i-15], 18) ^ (w[i-15] >> 3);
        uint32_t b = nz_ror(w[i-2], 17) ^ nz_ror(w[i-2], 19) ^ (w[i-2] >> 10);
        w[i] = w[i-16] + a + w[i-7] + b;
    }
    memcpy(v, s->h, sizeof(v));
    for (int i = 0; i < 64; ++i) {
        uint32_t t1 = v[7] + (nz_ror(v[4], 6) ^ nz_ror(v[4], 11) ^ nz_ror(v[4], 25))
                    + ((v[4] & v[5]) ^ (~v[4] & v[6])) + K[i] + w[i];
        uint32_t t2 = (nz_ror(v[0], 2) ^ nz_ror(v[0], 13) ^ nz_ror(v[0], 22))
                    + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
        memmove(v + 1, v, 7 * sizeof(uint32_t));
        v[4] += t1;
        v[0] = t1 + t2;
    }
    for (int i = 0; i < 8; ++i) s->h[i] += v[i];
}

static void nz_sha_init(NzSha* s) {
    static const uint32_t H[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    memcpy(s->h, H, sizeof(H)); s->len = 0; s->n = 0;
}
static void nz_sha_update(NzSha* s, const void* data, size_t len) {
    const uint8_t* p = (const uint8_t*)data;
    s->len += len;
    while (len--) { s->buf[s->n++] = *p++; if (s->n == 64) { nz_sha_block(s, s->buf); s->n = 0; } }
}
static void nz_sha_final(NzSha* s, uint8_t out[32]) {
    const uint64_t bits = s->len * 8;
    uint8_t b = 0x80; nz_sha_update(s, &b, 1);
    b = 0; while (s->n != 56) nz_sha_update(s, &b, 1);
    for (int i = 7; i >= 0; --i) { b = (uint8_t)(bits >> (8 * i)); nz_sha_update(s, &b, 1); }
    for (int i = 0; i < 32; ++i) out[i] = (uint8_t)(s->h[i / 4] >> (24 - 8 * (i % 4)));
}

static void nz_hmac(const uint8_t* key, size_t klen, const void* msg, size_t mlen, uint8_t out[32]) {
    uint8_t k[64] = {0}, pad[64];
    NzSha s;
    if (klen > 64) { nz_sha_init(&s); nz_sha_update(&s, key, klen); nz_sha_final(&s, k); }
    else memcpy(k, key, klen);
    for (int i = 0; i < 64; ++i) pad[i] = k[i] ^ 0x36;
    nz_sha_init(&s); nz_sha_update(&s, pad, 64); nz_sha_update(&s, msg, mlen); nz_sha_final(&s, out);
    for (int i = 0; i < 64; ++i) pad[i] = k[i] ^ 0x5c;
    nz_sha_init(&s); nz_sha_update(&s, pad, 64); nz_sha_update(&s, out, 32); nz_sha_final(&s, out);
}

static char* nz_hex(const uint8_t* d, size_t n) {
    static const char H[] = "0123456789abcdef";
    char* r = (char*)malloc(2 * n + 1);
    if (!r) nz_throw_kind("OutOfMemoryException", "out of memory");
    for (size_t i = 0; i < n; ++i) { r[2*i] = H[d[i] >> 4]; r[2*i+1] = H[d[i] & 15]; }
    r[2*n] = '\0';
    return r;
}
static int nz_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    nz_throw_kind("SecurityException", "SecurityException: invalid hex text");
    return 0;
}
static size_t nz_unhex(const char* h, uint8_t* out, size_t cap) {
    size_t n = h ? strlen(h) : 0;
    if (n % 2 || n / 2 > cap) nz_throw_kind("SecurityException", "SecurityException: invalid hex text");
    for (size_t i = 0; i < n / 2; ++i) out[i] = (uint8_t)(nz_nibble(h[2*i]) << 4 | nz_nibble(h[2*i+1]));
    return n / 2;
}

char* nz_random_hex(int64_t bytes) {
    uint8_t d[1024];
    if (bytes < 0 || bytes > (int64_t)sizeof(d))
        nz_throw_kind("SecurityException", "SecurityException: random length must be 0..1024");
    int ok = 1;
#ifdef _WIN32
    for (int64_t i = 0; i < bytes; ++i) { unsigned int v; if (rand_s(&v) != 0) { ok = 0; break; } d[i] = (uint8_t)v; }
#else
    FILE* f = fopen("/dev/urandom", "rb");
    ok = f && fread(d, 1, (size_t)bytes, f) == (size_t)bytes;
    if (f) fclose(f);
#endif
    if (!ok) nz_throw_kind("SecurityException", "SecurityException: no system random source");
    return nz_hex(d, (size_t)bytes);
}

char* nz_hmac_sha256_hex(const char* keyHex, const char* message) {
    uint8_t key[128], out[32];
    size_t klen = nz_unhex(keyHex, key, sizeof(key));
    if (!message) message = "";
    nz_hmac(key, klen, message, strlen(message), out);
    return nz_hex(out, 32);
}

/* PBKDF2-HMAC-SHA256, 64 bytes of output (two blocks). */
char* nz_pbkdf2_hex(const char* password, const char* saltHex, int64_t iterations) {
    uint8_t salt[68], out[64], u[32], t[32];
    size_t slen = nz_unhex(saltHex, salt, 64);
    if (!password) password = "";
    if (iterations < 1) iterations = 1;
    for (int block = 1; block <= 2; ++block) {
        salt[slen] = salt[slen+1] = salt[slen+2] = 0; salt[slen+3] = (uint8_t)block;
        nz_hmac((const uint8_t*)password, strlen(password), salt, slen + 4, u);
        memcpy(t, u, 32);
        for (int64_t i = 1; i < iterations; ++i) {
            nz_hmac((const uint8_t*)password, strlen(password), u, 32, u);
            for (int j = 0; j < 32; ++j) t[j] ^= u[j];
        }
        memcpy(out + 32 * (block - 1), t, 32);
    }
    return nz_hex(out, 64);
}


/* ---- HTTPS for nz.net ------------------------------------------------------
 * The platform TLS stack does the work and always verifies the certificate and
 * the host name: WinHTTP on Windows, the system libcurl (loaded at run time,
 * so nothing extra is linked or shipped) on Linux and macOS.
 * Returns "R<raw HTTP response>" or "E<error message>". */
typedef struct { char* p; size_t n, cap, max; int overflow; } NzBuf;

static int nz_buf_add(NzBuf* b, const void* data, size_t n) {
    if (n > b->max - b->n) { b->overflow = 1; return 0; }
    if (b->n + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 4096;
        while (cap < b->n + n + 1) cap *= 2;
        char* grown = (char*)realloc(b->p, cap);
        if (!grown) return 0;
        b->p = grown;
        b->cap = cap;
    }
    memcpy(b->p + b->n, data, n);
    b->n += n;
    b->p[b->n] = '\0';
    return 1;
}

static char* nz_https_error(const char* what) {
    char msg[384];
    snprintf(msg, sizeof msg, "E%s", what);
    return nz_str_dup(msg);
}

/* A CR or LF inside the method or a header would let data inject extra headers. */
static int nz_https_header_ok(const char* s) {
    return s && !strchr(s, '\r') && !strchr(s, '\n');
}

/* "R" + response, without interim 1xx blocks and without Transfer-Encoding
 * (both stacks have already decoded chunked bodies). */
static char* nz_https_result(const char* head, size_t headLen, const char* body, size_t bodyLen) {
    char* out = (char*)malloc(headLen + bodyLen + 2);
    if (!out) return nz_https_error("out of memory");
    size_t n = 0;
    out[n++] = 'R';
    const char* line = head;
    const char* end = head + headLen;
    while (line < end) {
        const char* nl = (const char*)memchr(line, '\n', (size_t)(end - line));
        size_t len = nl ? (size_t)(nl - line) + 1 : (size_t)(end - line);
        const char* key = "transfer-encoding:";
        size_t i = 0;
        while (key[i] && i < len && tolower((unsigned char)line[i]) == key[i]) i++;
        if (key[i]) { memcpy(out + n, line, len); n += len; }
        line += len;
    }
    memcpy(out + n, body, bodyLen);
    out[n + bodyLen] = '\0';
    return out;
}

#if defined(_WIN32)
static wchar_t* nz_https_wide(const char* s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    wchar_t* w = (wchar_t*)malloc((size_t)(n > 0 ? n : 1) * sizeof(wchar_t));
    if (w) { w[0] = 0; if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n); }
    return w;
}

char* nz_https_exchange(const char* method, const char* url, NzStrArray* names, NzStrArray* values,
                        const char* body, int64_t timeoutMs, int64_t maxBytes) {
    if (!nz_https_header_ok(method) || !nz_https_header_ok(url)) return nz_https_error("invalid method or URL");
    NzBuf hdr = {0}; hdr.max = 1 << 20;
    for (int64_t i = 0; names && values && i < names->length && i < values->length; ++i) {
        if (!nz_https_header_ok(names->data[i]) || !nz_https_header_ok(values->data[i]))
            return nz_https_error("line break in a request header");
        nz_buf_add(&hdr, names->data[i], strlen(names->data[i]));
        nz_buf_add(&hdr, ": ", 2);
        nz_buf_add(&hdr, values->data[i], strlen(values->data[i]));
        nz_buf_add(&hdr, "\r\n", 2);
    }
    wchar_t* wurl = nz_https_wide(url);
    wchar_t* wmethod = nz_https_wide(method);
    wchar_t* wheaders = nz_https_wide(hdr.p ? hdr.p : "");
    HINTERNET session = NULL, connect = NULL, request = NULL;
    NzBuf data = {0}; data.max = maxBytes > 0 ? (size_t)maxBytes : 16777216;
    char* result = NULL;
    wchar_t host[256];
    URL_COMPONENTS u;
    memset(&u, 0, sizeof u);
    u.dwStructSize = sizeof u;
    u.lpszHostName = host;
    u.dwHostNameLength = 256;
    u.dwUrlPathLength = (DWORD)-1;
    if (!wurl || !wmethod || !wheaders || !WinHttpCrackUrl(wurl, 0, 0, &u)) { result = nz_https_error("invalid URL"); goto done; }
    session = WinHttpOpen(L"nz-http-client/0.1", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (session) {
        int t = (int)(timeoutMs > 0 ? timeoutMs : 30000);
        WinHttpSetTimeouts(session, t, t, t, t);
        connect = WinHttpConnect(session, host, u.nPort, 0);
    }
    if (connect)
        request = WinHttpOpenRequest(connect, wmethod, u.lpszUrlPath, NULL, WINHTTP_NO_REFERER,
                                     WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (request) {
        DWORD never = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;   /* nz.net follows redirects itself */
        WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &never, sizeof never);
        DWORD len = (DWORD)(body ? strlen(body) : 0);
        if (WinHttpSendRequest(request, wheaders, (DWORD)-1L, len ? (LPVOID)body : WINHTTP_NO_REQUEST_DATA, len, len, 0)
            && WinHttpReceiveResponse(request, NULL)) {
            DWORD bytes = 0;
            WinHttpQueryHeaders(request, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, NULL, &bytes, WINHTTP_NO_HEADER_INDEX);
            wchar_t* raw = (wchar_t*)malloc(bytes + sizeof(wchar_t));
            if (raw && WinHttpQueryHeaders(request, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, raw, &bytes, WINHTTP_NO_HEADER_INDEX)) {
                int n = WideCharToMultiByte(CP_UTF8, 0, raw, -1, NULL, 0, NULL, NULL);
                char* head = (char*)malloc((size_t)(n > 0 ? n : 1));
                if (head && n > 0) {
                    WideCharToMultiByte(CP_UTF8, 0, raw, -1, head, n, NULL, NULL);
                    char chunk[16384];
                    DWORD got = 0;
                    BOOL ok = TRUE;
                    while ((ok = WinHttpReadData(request, chunk, sizeof chunk, &got)) && got)
                        if (!nz_buf_add(&data, chunk, got)) break;
                    if (data.overflow) result = nz_https_error("response is larger than maxResponseBytes");
                    else if (ok) result = nz_https_result(head, strlen(head), data.p ? data.p : "", data.n);
                }
                free(head);
            }
            free(raw);
        }
    }
    if (!result) {
        char what[96];
        snprintf(what, sizeof what, "HTTPS request failed (WinHTTP error %lu)", (unsigned long)GetLastError());
        result = nz_https_error(what);
    }
done:
    if (request) WinHttpCloseHandle(request);
    if (connect) WinHttpCloseHandle(connect);
    if (session) WinHttpCloseHandle(session);
    free(wurl); free(wmethod); free(wheaders); free(hdr.p); free(data.p);
    return result;
}
#else
/* Stable libcurl ABI: only what is used here, so no curl headers are needed. */
typedef void* (*NzCurlInit)(void);
typedef int   (*NzCurlSetopt)(void*, int, ...);
typedef int   (*NzCurlPerform)(void*);
typedef void  (*NzCurlCleanup)(void*);
typedef void* (*NzCurlAppend)(void*, const char*);
typedef void  (*NzCurlFreeList)(void*);
typedef const char* (*NzCurlStrerror)(int);
static struct {
    NzCurlInit init; NzCurlSetopt setopt; NzCurlPerform perform; NzCurlCleanup cleanup;
    NzCurlAppend append; NzCurlFreeList freeList; NzCurlStrerror strerr;
    int ready;
} nz_curl;
static pthread_once_t nz_curl_once = PTHREAD_ONCE_INIT;

static void nz_curl_load(void) {
    static const char* libs[] = {"libcurl.so.4", "libcurl-gnutls.so.4", "libcurl.4.dylib", "/usr/lib/libcurl.4.dylib"};
    void* h = NULL;
    for (size_t i = 0; !h && i < sizeof libs / sizeof libs[0]; ++i) h = dlopen(libs[i], RTLD_NOW | RTLD_LOCAL);
    if (!h) return;
    int (*global)(long) = (int (*)(long))dlsym(h, "curl_global_init");
    nz_curl.init = (NzCurlInit)dlsym(h, "curl_easy_init");
    nz_curl.setopt = (NzCurlSetopt)dlsym(h, "curl_easy_setopt");
    nz_curl.perform = (NzCurlPerform)dlsym(h, "curl_easy_perform");
    nz_curl.cleanup = (NzCurlCleanup)dlsym(h, "curl_easy_cleanup");
    nz_curl.append = (NzCurlAppend)dlsym(h, "curl_slist_append");
    nz_curl.freeList = (NzCurlFreeList)dlsym(h, "curl_slist_free_all");
    nz_curl.strerr = (NzCurlStrerror)dlsym(h, "curl_easy_strerror");
    nz_curl.ready = global && nz_curl.init && nz_curl.setopt && nz_curl.perform && nz_curl.cleanup &&
                    nz_curl.append && nz_curl.freeList && nz_curl.strerr && global(3L) == 0;
}

static size_t nz_curl_write(char* p, size_t size, size_t n, void* userdata) {
    return nz_buf_add((NzBuf*)userdata, p, size * n) ? size * n : 0;
}

char* nz_https_exchange(const char* method, const char* url, NzStrArray* names, NzStrArray* values,
                        const char* body, int64_t timeoutMs, int64_t maxBytes) {
    pthread_once(&nz_curl_once, nz_curl_load);
    if (!nz_curl.ready) return nz_https_error("HTTPS needs libcurl (libcurl.so.4 / libcurl.4.dylib), which was not found");
    if (!nz_https_header_ok(method) || !nz_https_header_ok(url)) return nz_https_error("invalid method or URL");

    void* list = nz_curl.append(NULL, "Expect:");
    for (int64_t i = 0; names && values && i < names->length && i < values->length; ++i) {
        const char* k = names->data[i];
        const char* v = values->data[i];
        if (!nz_https_header_ok(k) || !nz_https_header_ok(v)) {
            nz_curl.freeList(list);
            return nz_https_error("line break in a request header");
        }
        size_t len = strlen(k) + strlen(v) + 3;
        char* line = (char*)malloc(len);
        if (!line) continue;
        snprintf(line, len, *v ? "%s: %s" : "%s;", k, v);
        list = nz_curl.append(list, line);
        free(line);
    }

    void* c = nz_curl.init();
    if (!c) { nz_curl.freeList(list); return nz_https_error("cannot start libcurl"); }
    NzBuf data = {0};
    data.max = (maxBytes > 0 ? (size_t)maxBytes : 16777216) + 65536;   /* headers + body */
    char err[256] = "";
    const int head = strcmp(method, "HEAD") == 0;
    nz_curl.setopt(c, 10002 /* URL */, url);
    nz_curl.setopt(c, 181   /* PROTOCOLS: https only */, 2L);
    nz_curl.setopt(c, 10010 /* ERRORBUFFER */, err);
    nz_curl.setopt(c, 99    /* NOSIGNAL */, 1L);
    nz_curl.setopt(c, 155   /* TIMEOUT_MS */, (long)(timeoutMs > 0 ? timeoutMs : 30000));
    nz_curl.setopt(c, 84    /* HTTP_VERSION 1.1 */, 2L);
    nz_curl.setopt(c, 42    /* HEADER */, 1L);
    nz_curl.setopt(c, 265   /* SUPPRESS_CONNECT_HEADERS */, 1L);
    nz_curl.setopt(c, 20011 /* WRITEFUNCTION */, nz_curl_write);
    nz_curl.setopt(c, 10001 /* WRITEDATA */, &data);
    nz_curl.setopt(c, 10023 /* HTTPHEADER */, list);
    const char* ca = getenv("NZ_CA_BUNDLE");      /* extra trust for private CAs */
    if (ca && *ca) nz_curl.setopt(c, 10065 /* CAINFO */, ca);
    if (head) nz_curl.setopt(c, 44 /* NOBODY */, 1L);
    else {
        nz_curl.setopt(c, 10036 /* CUSTOMREQUEST */, method);
        if ((body && *body) || !strcmp(method, "POST") || !strcmp(method, "PUT") || !strcmp(method, "PATCH")) {
            nz_curl.setopt(c, 60 /* POSTFIELDSIZE */, (long)(body ? strlen(body) : 0));
            nz_curl.setopt(c, 10015 /* POSTFIELDS */, body ? body : "");
        }
    }
    const int rc = nz_curl.perform(c);
    char* result;
    if (data.overflow) result = nz_https_error("response is larger than maxResponseBytes");
    else if (rc != 0) result = nz_https_error(*err ? err : nz_curl.strerr(rc));
    else {
        const char* p = data.p ? data.p : "";
        const char* sep = strstr(p, "\r\n\r\n");
        while (sep && !strncmp(p, "HTTP/1.1 1", 10)) { p = sep + 4; sep = strstr(p, "\r\n\r\n"); }
        const size_t total = data.p ? data.n - (size_t)(p - data.p) : 0;
        const size_t headLen = sep ? (size_t)(sep - p) + 4 : total;
        result = nz_https_result(p, headLen, p + headLen, total - headLen);
    }
    nz_curl.cleanup(c);
    nz_curl.freeList(list);
    free(data.p);
    return result;
}
#endif

/* ---- nz.system.encoding: Base64, hex and URL (percent) encoding ------------------ */
static const char nz_b64_std[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static const char nz_b64_url[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

static void nz_encoding_fail(const char* msg) { nz_throw_kind("EncodingException", msg); }

char* nz_enc_base64(const char* s, int64_t urlSafe) {
    if (!s) s = "";
    const unsigned char* in = (const unsigned char*)s;
    const char* t = urlSafe ? nz_b64_url : nz_b64_std;
    const size_t n = strlen(s);
    char* out = (char*)malloc((n + 2) / 3 * 4 + 1);
    if (!out) nz_throw_kind("OutOfMemoryException", "out of memory");
    size_t o = 0;
    for (size_t i = 0; i < n; i += 3) {
        const size_t rest = n - i;
        const unsigned v = ((unsigned)in[i] << 16) | (rest > 1 ? (unsigned)in[i + 1] << 8 : 0) | (rest > 2 ? in[i + 2] : 0);
        out[o++] = t[v >> 18];
        out[o++] = t[(v >> 12) & 63];
        if (rest > 1) out[o++] = t[(v >> 6) & 63]; else if (!urlSafe) out[o++] = '=';
        if (rest > 2) out[o++] = t[v & 63];        else if (!urlSafe) out[o++] = '=';
    }
    out[o] = '\0';
    return out;
}

/* NZ strings are UTF-8 text without NUL: binary results are rejected, not cut. */
static int nz_utf8_valid(const unsigned char* s, size_t n) {
    for (size_t i = 0; i < n;) {
        const unsigned char c = s[i];
        size_t len; unsigned cp, min;
        if (c == 0) return 0;
        if (c < 0x80) { i++; continue; }
        if ((c & 0xE0) == 0xC0) { len = 2; cp = c & 31; min = 0x80; }
        else if ((c & 0xF0) == 0xE0) { len = 3; cp = c & 15; min = 0x800; }
        else if ((c & 0xF8) == 0xF0) { len = 4; cp = c & 7; min = 0x10000; }
        else return 0;
        if (i + len > n) return 0;
        for (size_t k = 1; k < len; k++) {
            if ((s[i + k] & 0xC0) != 0x80) return 0;
            cp = (cp << 6) | (s[i + k] & 63);
        }
        if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return 0;
        i += len;
    }
    return 1;
}

static char* nz_enc_text(char* out, size_t n) {
    if (!nz_utf8_valid((const unsigned char*)out, n)) nz_encoding_fail("decoded data is not UTF-8 text");
    out[n] = '\0';
    return out;
}

char* nz_dec_base64(const char* s, int64_t urlSafe) {
    if (!s) s = "";
    const char* t = urlSafe ? nz_b64_url : nz_b64_std;
    size_t n = strlen(s), pad = 0;
    while (n && s[n - 1] == '=' && pad < 2) { n--; pad++; }
    if (n % 4 == 1 || (pad && (n + pad) % 4 != 0) || (!urlSafe && (n + pad) % 4 != 0))
        nz_encoding_fail("invalid Base64 length or padding");
    char* out = (char*)malloc(n / 4 * 3 + 4);
    if (!out) nz_throw_kind("OutOfMemoryException", "out of memory");
    unsigned acc = 0; int bits = 0; size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        const char* at = strchr(t, s[i]);
        if (!at) nz_encoding_fail("invalid Base64 character");
        acc = (acc << 6) | (unsigned)(at - t);
        bits += 6;
        if (bits >= 8) { bits -= 8; out[o++] = (char)((acc >> bits) & 0xFF); }
    }
    return nz_enc_text(out, o);
}

static int nz_hex_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

char* nz_enc_hex(const char* s) {
    if (!s) s = "";
    const size_t n = strlen(s);
    char* out = (char*)malloc(n * 2 + 1);
    if (!out) nz_throw_kind("OutOfMemoryException", "out of memory");
    for (size_t i = 0; i < n; i++) snprintf(out + i * 2, 3, "%02x", (unsigned char)s[i]);
    out[n * 2] = '\0';
    return out;
}

char* nz_dec_hex(const char* s) {
    if (!s) s = "";
    const size_t n = strlen(s);
    if (n % 2) nz_encoding_fail("hex text must have an even length");
    char* out = (char*)malloc(n / 2 + 1);
    if (!out) nz_throw_kind("OutOfMemoryException", "out of memory");
    for (size_t i = 0; i < n; i += 2) {
        const int hi = nz_hex_value(s[i]), lo = nz_hex_value(s[i + 1]);
        if (hi < 0 || lo < 0) nz_encoding_fail("invalid hex character");
        out[i / 2] = (char)(hi * 16 + lo);
    }
    return nz_enc_text(out, n / 2);
}

/* RFC 3986: everything but the unreserved characters is percent-encoded. */
char* nz_enc_url(const char* s) {
    if (!s) s = "";
    char* out = (char*)malloc(strlen(s) * 3 + 1);
    if (!out) nz_throw_kind("OutOfMemoryException", "out of memory");
    size_t o = 0;
    for (const unsigned char* p = (const unsigned char*)s; *p; p++) {
        if ((*p < 128 && isalnum(*p)) || *p == '-' || *p == '_' || *p == '.' || *p == '~') out[o++] = (char)*p;
        else { snprintf(out + o, 4, "%%%02X", *p); o += 3; }
    }
    out[o] = '\0';
    return out;
}

char* nz_dec_url(const char* s, int64_t plusAsSpace) {
    if (!s) s = "";
    const size_t n = strlen(s);
    char* out = (char*)malloc(n + 1);
    if (!out) nz_throw_kind("OutOfMemoryException", "out of memory");
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '%') {
            const int hi = i + 1 < n ? nz_hex_value(s[i + 1]) : -1;
            const int lo = i + 2 < n ? nz_hex_value(s[i + 2]) : -1;
            if (hi < 0 || lo < 0) nz_encoding_fail("invalid percent escape");
            out[o++] = (char)(hi * 16 + lo);
            i += 2;
        } else out[o++] = (plusAsSpace && s[i] == '+') ? ' ' : s[i];
    }
    return nz_enc_text(out, o);
}
