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
    if (!a || index < 0 || index >= a->length) nz_throw("array index out of bounds");
    return nz_str_dup(a->data[index]);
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
    char* copy = nz_str_dup(value); /* dup first: value may be the old element */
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
    if (s) fputs(s, stdout);
    fputc('\n', stdout);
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
 * Exceptions – setjmp / longjmp stack
 * ================================================================ */
#include <setjmp.h>

#define NZ_MAX_TRY 64

typedef struct {
    jmp_buf buf;
    char*   message;
} NzTryFrame;

static NzTryFrame nz_try_stack[NZ_MAX_TRY];
static int        nz_try_sp = 0;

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
    if (end == s || errno == ERANGE || value > INT32_MAX || value < INT32_MIN)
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
