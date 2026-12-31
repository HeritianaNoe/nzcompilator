#ifndef NZ_RUNTIME_H
#define NZ_RUNTIME_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct NzObject {
    int32_t refcount;
    void (*destroy)(struct NzObject*);
} NzObject;

void nz_retain(NzObject* obj);
void nz_release(NzObject* obj);

/* Allocation monitoring & future GC */
void*  nz_alloc(size_t size);
void   nz_free(void* p, size_t size);
long   nz_gc_alloc_count(void);
long   nz_gc_free_count(void);
long   nz_gc_live_bytes(void);
long   nz_gc_peak_bytes(void);
void   nz_gc_collect(void);

/* Thread lifecycle */
void*       nz_thread_new(void (*entry)(void*), void* args);
void        nz_thread_start(void* t);
void        nz_thread_wait(void* t);
bool        nz_thread_is_alive(void* t);
void        nz_thread_sleep(int32_t ms);
void        nz_threads_wait_all(void);
/* Fixed-size pool; submit accepts an owned nz_object_new argument block. */
void*       nz_thread_pool_new(int32_t workers);
void        nz_thread_pool_submit(void* pool, void (*entry)(void*), void* args);
/* wait waits for idle; shutdown drains queued work and rejects new submissions. */
void        nz_thread_pool_wait(void* pool);
void        nz_thread_pool_shutdown(void* pool);
int32_t     nz_thread_pool_size(void* pool);
int32_t     nz_thread_get_state(void* p);
const char* nz_thread_state_name(int32_t state);

typedef struct {
    NzObject  header;
    int64_t*  data;
    int64_t   length;
    int64_t   capacity;
} NzIntArray;

NzIntArray* nz_int_array_new(void);
NzIntArray* nz_int_array_filled(int64_t length);
void        nz_int_array_push(NzIntArray* a, int64_t value);
int64_t     nz_int_array_get(NzIntArray* a, int64_t index);
void        nz_int_array_set(NzIntArray* a, int64_t index, int64_t value);
void        nz_int_array_remove(NzIntArray* a, int64_t index);
void        nz_int_array_remove_value(NzIntArray* a, int64_t value);
int64_t     nz_int_array_length(NzIntArray* a);
bool        nz_int_array_is_empty(NzIntArray* a);
void        nz_int_array_free(NzIntArray* a);

typedef struct {
    NzObject  header;
    char**    data;
    int64_t   length;    /* same offset and width as NzIntArray::length: the generated code */
    int64_t   capacity;  /* calls nz_int_array_length() on every kind of array */
} NzStrArray;

NzStrArray* nz_str_array_new(void);
void        nz_str_array_push(NzStrArray* a, const char* value);

/* nz.io.csv: tokens are "F<text>" (field), "R" (end of row), "E<message>" (syntax error). */
NzStrArray* nz_csv_tokenize(const char* text, const char* delim);
char*       nz_csv_format(NzStrArray* tokens, const char* delim);
const char* nz_str_array_get(NzStrArray* a, int64_t index);
void        nz_str_array_remove(NzStrArray* a, int64_t index);
void        nz_str_array_remove_value(NzStrArray* a, const char* value);
int64_t     nz_str_array_length(NzStrArray* a);
bool        nz_str_array_is_empty(NzStrArray* a);

/* insert / reverse / sort / max / min / sum on arrays ("wide" = double, objects, nested arrays). */
void    nz_int_array_insert(NzIntArray* a, int64_t index, int64_t value);
void    nz_str_array_insert(NzStrArray* a, int64_t index, const char* value);
void    nz_wide_array_insert(void* a, int64_t index, int64_t bits);
void    nz_int_array_reverse(void* a);   /* int, bool and wide arrays */
void    nz_str_array_reverse(NzStrArray* a);
void    nz_int_array_sort(NzIntArray* a);
void    nz_double_array_sort(void* a);
void    nz_str_array_sort(NzStrArray* a);
int64_t nz_int_array_max(NzIntArray* a);
int64_t nz_int_array_min(NzIntArray* a);
int64_t nz_int_array_sum(NzIntArray* a);
double  nz_double_array_max(void* a);
double  nz_double_array_min(void* a);
double  nz_double_array_sum(void* a);

char* nz_str_concat(const char* a, const char* b);
/* "[10, 25, 30]": desc describes one element (i b s d e, "o<slot>;" toString, "[..." nested, x). */
char* nz_array_to_string(void* arr, const char* desc);
char* nz_str_from_int(int64_t v);
char* nz_str_from_double(double v);
char* nz_str_from_bool(bool v);
char* nz_str_dup(const char* s);
char* nz_str_interpolate(const char** parts);

void nz_write_str(const char* s);
void nz_write_int(int64_t v);
void nz_write_double(double v);
void nz_write_bool(bool v);
void nz_write(const char* s);
char* nz_read_line(void);

/* ---- String methods ---- */
int64_t     nz_str_length(const char* s);   /* code points */
int64_t     nz_byte_length(const char* s);  /* UTF-8 bytes */
char*       nz_byte_left(const char* s, int64_t n);   /* first n bytes */
bool        nz_str_starts_with(const char* s, const char* prefix);
bool        nz_str_ends_with(const char* s, const char* suffix);
char*       nz_str_substring(const char* s, int64_t beginIndex);
char*       nz_str_substring2(const char* s, int64_t beginIndex, int64_t endIndex);
int32_t     nz_str_index_of(const char* s, const char* needle);
int32_t     nz_str_index_of_from(const char* s, const char* needle, int64_t from);
int32_t     nz_str_last_index_of(const char* s, const char* needle);
char*       nz_str_to_lower(const char* s);
char*       nz_str_to_upper(const char* s);

/* ---- Int / Double parse & format ---- */
int64_t     nz_parse_int(const char* s);
int64_t     nz_parse_int_base(const char* s, int64_t base);
char*       nz_str_trim(const char* s);
bool        nz_str_is_empty(const char* s);
double      nz_parse_double(const char* s);
bool        nz_parse_bool(const char* s);
char*       nz_str_char_at(const char* s, int64_t index);
int64_t     nz_double_to_int(double v);
char*       nz_to_binary_string(int64_t v);
char*       nz_to_hex_string(int64_t v);
char*       nz_to_octal_string(int64_t v);

void        nz_str_array_set(NzStrArray* a, int64_t index, const char* value);
bool        nz_str_equals(const char* a, const char* b);
int64_t     nz_str_compare(const char* a, const char* b);
void        nz_main_finish(void);
char*       nz_random_hex(int64_t bytes);
char*       nz_hmac_sha256_hex(const char* keyHex, const char* message);
char*       nz_pbkdf2_hex(const char* password, const char* saltHex, int64_t iterations);
char*       nz_win_cmdline(const char* cmd, NzStrArray* args);
extern int32_t nz_http_recv_deadline_ms;
int64_t     nz_check_divisor(int64_t d);

char*       nz_int_to_base(int64_t v, int64_t base);

/* ---- Files ---- */
void        nz_file_write(const char* path, const char* content, int32_t mode);
char*       nz_file_read(const char* path);
bool        nz_file_exists(const char* path);
void        nz_file_write_bytes(const char* path, NzIntArray* bytes, int32_t mode);
NzIntArray* nz_file_read_bytes(const char* path);
int64_t     nz_file_size(const char* path);
int64_t     nz_char_code(const char* s, int64_t index); /* unsigned byte at index */
char*       nz_from_char_code(int64_t code);            /* 1-char string */

/* ---- Path (nz.io.Path) ---- */
char*       nz_path_normalize(const char* path);
char*       nz_path_join(const char* a, const char* b);
char*       nz_path_parent(const char* path);
char*       nz_path_filename(const char* path);
bool        nz_path_is_absolute(const char* path);
bool        nz_path_is_file(const char* path);
bool        nz_path_is_dir(const char* path);
bool        nz_path_mkdir(const char* path, int32_t recursive);
bool        nz_path_remove(const char* path, int32_t recursive);
NzStrArray* nz_path_list_dir(const char* path);
char*       nz_path_cwd(void);
char*       nz_path_absolute(const char* path);
bool        nz_path_copy(const char* src, const char* dst);
bool        nz_path_rename(const char* src, const char* dst);
char*       nz_path_home(void);
char*       nz_path_temp_dir(void);

/* ---- Process (nz.io.Process) ---- */
int32_t     nz_proc_spawn(const char* cmd, NzStrArray* args, const char* workDir);
bool        nz_proc_is_running(int32_t handleId);
int32_t     nz_proc_wait(int32_t handleId);
bool        nz_proc_kill(int32_t handleId);
int32_t     nz_proc_exec(const char* cmd, NzStrArray* args, const char* workDir);
char*       nz_proc_last_stdout(void);
char*       nz_proc_last_stderr(void);
char*       nz_proc_get_env(const char* key);
bool        nz_proc_set_env(const char* key, const char* value);
int32_t     nz_proc_current_pid(void);

/* ---- Process exit & command-line args (nz.system) ---- */
void        nz_exit(int32_t code);
NzStrArray* nz_args_from_argv(int argc, char** argv);
void        nz_set_args(int argc, char** argv);   /* called by the generated main */
NzStrArray* nz_args(void);                        /* System.args() */
char*       nz_user_name(void);
char*       nz_platform_operating_system(void);
char*       nz_platform_operating_system_version(void);
bool        nz_platform_is_windows(void);
bool        nz_platform_is_linux(void);
bool        nz_platform_is_macos(void);

/* ---- HTTP socket transport (nz.io.HttpServer / HttpClient) ---- */
int32_t     nz_http_listen(const char* host, int32_t port);
int32_t     nz_http_accept(int32_t listenFd);
char*       nz_http_peer_addr(int32_t connFd);
char*       nz_http_recv(int32_t connFd, int32_t maxBytes);
void        nz_http_send(int32_t connFd, const char* data);
void        nz_http_close(int32_t fd);
int32_t     nz_http_connect(const char* host, int32_t port, int32_t timeoutMs);
char*       nz_http_recv_all(int32_t connFd, int32_t maxBytes);
char*       nz_http_dechunk(const char* body);
char*       nz_https_exchange(const char* method, const char* url, NzStrArray* names, NzStrArray* values,
                              const char* body, int64_t timeoutMs, int64_t maxBytes);
char*       nz_enc_base64(const char* s, int64_t urlSafe);
char*       nz_dec_base64(const char* s, int64_t urlSafe);
char*       nz_enc_hex(const char* s);
char*       nz_dec_hex(const char* s);
char*       nz_enc_url(const char* s);
char*       nz_dec_url(const char* s, int64_t plusAsSpace);

/* ---- Exceptions (setjmp / longjmp) ----
 * Each exception has a kind (class name) and a message. nz_throw deduces the kind from
 * the message ("XxxException: text", "division by zero", ...); nz_throw_kind sets it.
 * nz_exception_matches implements `catch (Kind e)`; `string`, "" and "Exception" catch all. */
void*       nz_try_push(void);
void        nz_try_end(void);
void        nz_throw(const char* msg);
const char* nz_caught_message(void);
const char* nz_caught_kind(void);
void        nz_throw_kind(const char* kind, const char* msg);
bool        nz_exception_matches(const char* kind, const char* catchKind);

/* ---- Pseudo-random (LCG) ---- */
void     nz_rand_seed(int32_t seed);
int32_t  nz_rand(void);
double   nz_rand_double(void);
int64_t  nz_rand_range(int64_t lo, int64_t hi);

typedef void* (*NzMethodPtr)(void*, ...);
typedef struct {
    const char*   class_name;
    int32_t       method_count;
    NzMethodPtr*  methods;
} NzVTable;

/* ---- Additional string methods ---- */
bool        nz_str_contains(const char* s, const char* needle);
char*       nz_str_replace(const char* s, const char* from, const char* to);
char*       nz_str_replace_all(const char* s, const char* from, const char* to);
NzStrArray* nz_str_split(const char* s, const char* delim);
char*       nz_str_join(NzStrArray* parts, const char* delim);
char*       nz_str_pad_left(const char* s, int64_t width, const char* pad);
char*       nz_str_pad_right(const char* s, int64_t width, const char* pad);
char*       nz_str_repeat(const char* s, int64_t times);
char*       nz_str_left(const char* s, int64_t n);
char*       nz_str_right(const char* s, int64_t n);
char*       nz_str_reverse(const char* s);
NzStrArray* nz_str_to_char(const char* s);

/* ---- Simple Regex (POSIX-like basic) ---- */
typedef struct NzRegex NzRegex;
NzRegex*    nz_regex_compile(const char* pattern);
void        nz_regex_free(NzRegex* re);
bool        nz_regex_matches(NzRegex* re, const char* text);
bool        nz_regex_find(NzRegex* re, const char* text);
NzStrArray* nz_regex_split(NzRegex* re, const char* text);
char*       nz_regex_replace(NzRegex* re, const char* text, const char* replacement);

/* ---- DateTime helpers ---- */
char*       nz_dt_format(int32_t y, int32_t m, int32_t d, int32_t h, int32_t mi, int32_t s, const char* fmt);
int32_t*    nz_dt_parse(const char* text, const char* fmt); /* returns 6 ints or null */
int32_t     nz_tz_offset_minutes(void); /* local offset from UTC */

#ifdef __cplusplus
}
#endif
#endif
