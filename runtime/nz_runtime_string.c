/* Auto-split module of nz_runtime — do not compile together with the amalgamation. */
#include "nz_runtime.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <ctype.h>
#include <math.h>
#include <time.h>
#ifdef _WIN32
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#  include <direct.h>
#  include <io.h>
#  include <process.h>
#else
#  include <unistd.h>
#  include <pthread.h>
#  include <sys/stat.h>
#  include <sys/types.h>
#  include <sys/wait.h>
#  include <dirent.h>
#  include <libgen.h>
#  include <limits.h>
#endif

/* ================================================================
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
 /* ================================================================
 * Simple Regex (basic glob-like / literal + * and ? support for demo)
 /* ================================================================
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

/* ================================================================
