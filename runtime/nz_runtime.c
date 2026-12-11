#include "nz_runtime.h"
#include <sys/types.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <windows.h>
#include <wchar.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include <pthread.h>
#include <time.h>
#include <errno.h>
#endif
#include <time.h>

#if defined(_MSC_VER)
#define NZ_TLS __declspec(thread)
#else
#define NZ_TLS _Thread_local
#endif

/* null representations: int = INT32_MIN, bool = 2, double = reserved NaN, others = NULL */
#define NZ_NULL_DOUBLE_BITS 0x7FF8000000004E5AULL
static bool nz_double_is_null(double v) {
    uint64_t b;
    memcpy(&b, &v, sizeof b);
    return b == NZ_NULL_DOUBLE_BITS;
}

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
    if (v == INT32_MIN) return nz_str_dup("null");
    snprintf(buf, sizeof(buf), "%d", v);
    return nz_str_dup(buf);
}

char* nz_str_from_double(double v) {
    char buf[64];
    if (nz_double_is_null(v)) return nz_str_dup("null");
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
    if (v == INT32_MIN) puts("null");
    else printf("%d\n", v);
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
 * ================================================================ */
#include <setjmp.h>

#define NZ_MAX_TRY 64

typedef struct {
    jmp_buf buf;
    char*   message;
} NzTryFrame;

static NZ_TLS NzTryFrame nz_try_stack[NZ_MAX_TRY];   /* one stack per thread */
static NZ_TLS int        nz_try_sp = 0;

/* setjmp() must be called by the function that owns the try block (the generated
 * code), never by a helper that returns: this only hands out the jmp_buf. */
void* nz_try_push(void) {
    if (nz_try_sp >= NZ_MAX_TRY) {
        fprintf(stderr, "nz: try nesting limit exceeded\n");
        abort();
    }
    NzTryFrame* f = &nz_try_stack[nz_try_sp++];
    f->message = NULL;
    return &f->buf;
}

/* The message is not freed: the catch variable still points to it. */
void nz_try_end(void) {
    if (nz_try_sp > 0) --nz_try_sp;
}

void nz_throw(const char* msg) {
    if (nz_try_sp <= 0) {
        fprintf(stderr, "Uncaught exception: %s\n", msg ? msg : "(null)");
        exit(1);
    }
    NzTryFrame* f = &nz_try_stack[nz_try_sp - 1];
    f->message = nz_str_dup(msg ? msg : "(null)");
#ifdef _WIN32
    longjmp(f->buf, 1);
#else
    _longjmp(f->buf, 1);
#endif
}

const char* nz_caught_message(void) {
    if (nz_try_sp <= 0) return "";
    NzTryFrame* f = &nz_try_stack[nz_try_sp - 1];
    return f->message ? f->message : "";
}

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
 * String methods
 * ================================================================ */
#include <ctype.h>
#include <errno.h>
#include <math.h>

int32_t nz_str_length(const char* s) {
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

char* nz_str_substring(const char* s, int32_t beginIndex) {
    if (!s) s = "";
    int32_t len = (int32_t)strlen(s);
    if (beginIndex < 0) beginIndex = 0;
    if (beginIndex > len) beginIndex = len;
    return nz_str_dup(s + beginIndex);
}

char* nz_str_substring2(const char* s, int32_t beginIndex, int32_t endIndex) {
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

int32_t nz_str_index_of_from(const char* s, const char* needle, int32_t from) {
    if (!s) s = "";
    int32_t len = (int32_t)strlen(s);
    if (from < 0) from = 0;
    if (from > len) from = len;
    if (!needle || !needle[0]) return from;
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
int32_t nz_parse_int_base(const char* s, int32_t base) {
    if (base != 2 && base != 8 && base != 10 && base != 16)
        nz_throw("NumberFormatException: unsupported base (use Base.Bin, Oct, Dec or Hex)");
    if (!s) nz_throw("NumberFormatException: null string");
    while (isspace((unsigned char)*s)) ++s;
    if (!*s) nz_throw("NumberFormatException: empty integer");
    errno = 0;
    char* end = NULL;
    long long value = strtoll(s, &end, base);
    if (end == s || errno == ERANGE || value > INT32_MAX || value <= INT32_MIN)   /* INT32_MIN means null */
        nz_throw("NumberFormatException: invalid integer or 32-bit overflow");
    while (isspace((unsigned char)*end)) ++end;
    if (*end != '\0') nz_throw("NumberFormatException: invalid character in integer");
    return (int32_t)value;
}

int32_t nz_parse_int(const char* s) {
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

char* nz_to_binary_string(int32_t v) {
    uint32_t u = (uint32_t)v;
    char buf[33];
    int i = 0;
    if (u == 0) {
        buf[i++] = '0';
    } else {
        char tmp[33];
        int n = 0;
        while (u) {
            tmp[n++] = (char)('0' + (u & 1u));
            u >>= 1;
        }
        while (n > 0) buf[i++] = tmp[--n];
    }
    buf[i] = '\0';
    return nz_str_dup(buf);
}

char* nz_to_hex_string(int32_t v) {
    char buf[16];
    /* lowercase hex, no 0x prefix (Java Integer.toHexString style) */
    snprintf(buf, sizeof(buf), "%x", (unsigned)v);
    return nz_str_dup(buf);
}

char* nz_to_octal_string(int32_t v) {
    char buf[16];
    snprintf(buf, sizeof(buf), "%o", (unsigned)v);
    return nz_str_dup(buf);
}

/* toString(int, base): signed ("-1010"), upper-case hexadecimal, no prefix. */
char* nz_int_to_base(int32_t v, int32_t base) {
    if (base != 2 && base != 8 && base != 10 && base != 16)
        nz_throw("toString: base must be Base.Bin, Base.Oct, Base.Dec or Base.Hex");
    char buf[34]; /* sign + 32 binary digits + NUL */
    char* p = buf + sizeof(buf) - 1;
    uint32_t u = v < 0 ? 0u - (uint32_t)v : (uint32_t)v; /* safe for INT32_MIN */
    *p = '\0';
    do {
        *--p = "0123456789ABCDEF"[u % (uint32_t)base];
        u /= (uint32_t)base;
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

int32_t nz_file_size(const char* path) {
    if (!path) return -1;
#ifdef _WIN32
    wchar_t* wp = nz_wide(path);
    struct _stat64 st;
    int rc = wp ? _wstat64(wp, &st) : -1;
    free(wp);
    if (rc != 0 || (st.st_mode & _S_IFMT) != _S_IFREG) return -1;
    if (st.st_size > 0x7fffffff) return -1;
    return (int32_t)st.st_size;
#else
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return -1;
    if (st.st_size > 0x7fffffff) return -1;
    return (int32_t)st.st_size;
#endif
}

/* ================================================================
 * Null checks, array pop, 64-bit arrays
 * ================================================================ */
void nz_check_int(int32_t v)    { if (v == INT32_MIN) nz_throw("NullPointerException: int is null"); }
void nz_check_double(double v)  { if (nz_double_is_null(v)) nz_throw("NullPointerException: double is null"); }
void nz_check_bool(uint8_t v)   { if (v == 2) nz_throw("NullPointerException: bool is null"); }
void nz_check_object(const void* p) { if (!p) nz_throw("NullPointerException: object is null"); }
char* nz_str_from_nbool(uint8_t v) { return nz_str_dup(v == 2 ? "null" : v ? "true" : "false"); }
const char* nz_str_or_null(const char* s) { return s ? s : "null"; }

const char* nz_obj_to_string(void* obj, int32_t slot) {
    if (!obj) return "null";
    void** vtable = *(void***)obj;
    return ((const char* (*)(void*))vtable[slot])(obj);
}

int32_t nz_int_array_pop(NzIntArray* a) {
    if (!a || a->length == 0) nz_throw("array index out of bounds");
    return a->data[--a->length];
}

char* nz_str_array_pop(NzStrArray* a) {
    if (!a || a->length == 0) nz_throw("array index out of bounds");
    char* v = a->data[--a->length];   /* ownership goes to the caller */
    a->data[a->length] = NULL;
    return v;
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
int64_t nz_wide_array_pop(void* p) {
    NzWideArray* a = (NzWideArray*)p;
    if (!a || a->length == 0) nz_throw("array index out of bounds");
    return a->data[--a->length];
}

/* ================================================================
 * Threads and locks (pthread / Win32)
 * ================================================================ */
typedef struct {
    void (*entry)(void*);
    void* args;
    int started;
#ifdef _WIN32
    HANDLE handle;
#else
    int finished;
    pthread_mutex_t mutex;
    pthread_cond_t done;
#endif
} NzThread;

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
    t->entry(t->args);
    InterlockedDecrement(&nz_running);
    return 0;
}
#else
static void* nz_thread_main(void* p) {
    NzThread* t = (NzThread*)p;
    t->entry(t->args);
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
#ifndef _WIN32
    pthread_mutex_init(&t->mutex, NULL);
    pthread_cond_init(&t->done, NULL);
#endif
    return t;
}

void nz_thread_start(void* p) {
    NzThread* t = (NzThread*)p;
    nz_check_object(t);
    if (t->started) nz_throw("ThreadException: thread already started");
    t->started = 1;
#ifdef _WIN32
    InterlockedIncrement(&nz_running);
    t->handle = CreateThread(NULL, 0, nz_thread_main, t, 0, NULL);
    if (!t->handle) { InterlockedDecrement(&nz_running); nz_throw("ThreadException: cannot start thread"); }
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
    WaitForSingleObject(t->handle, INFINITE);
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
    return WaitForSingleObject(t->handle, 0) == WAIT_TIMEOUT;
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

int32_t nz_char_code(const char* s, int32_t index) {
    if (!s || index < 0) return 0;
    size_t n = strlen(s);
    if ((size_t)index >= n) return 0;
    return (int32_t)(unsigned char)s[index];
}

char* nz_from_char_code(int32_t code) {
    if (code < 0) code = 0;
    if (code > 255) code = 255;
    char* s = (char*)malloc(2);
    if (!s) return NULL;
    s[0] = (char)(unsigned char)code;
    s[1] = '\0';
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

char* nz_str_pad_left(const char* s, int32_t width, const char* pad) {
    if (!s) s = "";
    if (!pad || !pad[0]) pad = " ";
    int32_t len = (int32_t)strlen(s);
    if (width <= len) return nz_str_dup(s);
    size_t plen = strlen(pad);
    int32_t need = width - len;
    char* out = (char*)malloc((size_t)width + 1);
    if (!out) return nz_str_dup(s);
    char* dest = out;
    for (int32_t i = 0; i < need; ++i) *dest++ = pad[i % plen];
    memcpy(dest, s, (size_t)len);
    out[width] = '\0';
    return out;
}

char* nz_str_pad_right(const char* s, int32_t width, const char* pad) {
    if (!s) s = "";
    if (!pad || !pad[0]) pad = " ";
    int32_t len = (int32_t)strlen(s);
    if (width <= len) return nz_str_dup(s);
    size_t plen = strlen(pad);
    int32_t need = width - len;
    char* out = (char*)malloc((size_t)width + 1);
    if (!out) return nz_str_dup(s);
    memcpy(out, s, (size_t)len);
    char* dest = out + len;
    for (int32_t i = 0; i < need; ++i) *dest++ = pad[i % plen];
    *dest = '\0';
    return out;
}

char* nz_str_repeat(const char* s, int32_t times) {
    if (!s || times <= 0) return nz_str_dup("");
    size_t n = strlen(s);
    char* out = (char*)malloc(n * (size_t)times + 1);
    if (!out) return nz_str_dup("");
    char* dest = out;
    for (int32_t i = 0; i < times; ++i) {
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
    char buf[128];
    char* out = (char*)malloc(256);
    if (!out) return nz_str_dup("");
    out[0] = '\0';
    const char* p = fmt;
    while (*p) {
        if (strncmp(p, "yyyy", 4) == 0) {
            sprintf(buf, "%04d", y); strcat(out, buf); p += 4;
        } else if (strncmp(p, "MM", 2) == 0) {
            sprintf(buf, "%02d", m); strcat(out, buf); p += 2;
        } else if (strncmp(p, "dd", 2) == 0) {
            sprintf(buf, "%02d", d); strcat(out, buf); p += 2;
        } else if (strncmp(p, "HH", 2) == 0) {
            sprintf(buf, "%02d", h); strcat(out, buf); p += 2;
        } else if (strncmp(p, "mm", 2) == 0) {
            sprintf(buf, "%02d", mi); strcat(out, buf); p += 2;
        } else if (strncmp(p, "ss", 2) == 0) {
            sprintf(buf, "%02d", s); strcat(out, buf); p += 2;
        } else {
            size_t len = strlen(out);
            out[len] = *p;
            out[len+1] = '\0';
            ++p;
        }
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
