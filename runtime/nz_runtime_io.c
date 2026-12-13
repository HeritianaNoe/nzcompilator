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
 /* ================================================================
 * Path API (nz.io.Path) — UTF-8 paths, POSIX + Win32
 * ================================================================ */
static char* nz_path_dup_clean(const char* p) {
    if (!p) return nz_str_dup("");
    return nz_str_dup(p);
}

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

bool nz_path_remove(const char* path, int32_t recursive) {
    if (!path || !*path) return false;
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

