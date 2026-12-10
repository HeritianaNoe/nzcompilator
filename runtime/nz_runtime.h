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

typedef struct {
    NzObject  header;
    int32_t*  data;
    int32_t   length;
    int32_t   capacity;
} NzIntArray;

NzIntArray* nz_int_array_new(void);
void        nz_int_array_push(NzIntArray* a, int32_t value);
int32_t     nz_int_array_get(NzIntArray* a, int32_t index);
void        nz_int_array_set(NzIntArray* a, int32_t index, int32_t value);
void        nz_int_array_remove(NzIntArray* a, int32_t index);
int32_t     nz_int_array_length(NzIntArray* a);
bool        nz_int_array_is_empty(NzIntArray* a);
void        nz_int_array_free(NzIntArray* a);

typedef struct {
    NzObject  header;
    char**    data;
    int32_t   length;
    int32_t   capacity;
} NzStrArray;

NzStrArray* nz_str_array_new(void);
void        nz_str_array_push(NzStrArray* a, const char* value);
const char* nz_str_array_get(NzStrArray* a, int32_t index);
void        nz_str_array_remove(NzStrArray* a, int32_t index);
int32_t     nz_str_array_length(NzStrArray* a);
bool        nz_str_array_is_empty(NzStrArray* a);

char* nz_str_concat(const char* a, const char* b);
char* nz_str_from_int(int32_t v);
char* nz_str_from_double(double v);
char* nz_str_from_bool(bool v);
char* nz_str_dup(const char* s);
char* nz_str_interpolate(const char** parts);

void nz_write_str(const char* s);
void nz_write_int(int32_t v);
void nz_write_double(double v);
void nz_write_bool(bool v);
void nz_write(const char* s);
char* nz_read_line(void);

/* ---- String methods ---- */
int32_t     nz_str_length(const char* s);
bool        nz_str_starts_with(const char* s, const char* prefix);
bool        nz_str_ends_with(const char* s, const char* suffix);
char*       nz_str_substring(const char* s, int32_t beginIndex);
char*       nz_str_substring2(const char* s, int32_t beginIndex, int32_t endIndex);
int32_t     nz_str_index_of(const char* s, const char* needle);
int32_t     nz_str_index_of_from(const char* s, const char* needle, int32_t from);
int32_t     nz_str_last_index_of(const char* s, const char* needle);
char*       nz_str_to_lower(const char* s);
char*       nz_str_to_upper(const char* s);

/* ---- Int / Double parse & format ---- */
int32_t     nz_parse_int(const char* s);
int32_t     nz_parse_int_base(const char* s, int32_t base);
char*       nz_str_trim(const char* s);
bool        nz_str_is_empty(const char* s);
double      nz_parse_double(const char* s);
char*       nz_to_binary_string(int32_t v);
char*       nz_to_hex_string(int32_t v);
char*       nz_to_octal_string(int32_t v);

void        nz_str_array_set(NzStrArray* a, int32_t index, const char* value);
bool        nz_str_equals(const char* a, const char* b);
void        nz_check_divisor(int32_t d);

char*       nz_int_to_base(int32_t v, int32_t base);

/* ---- Files ---- */
void        nz_file_write(const char* path, const char* content, int32_t mode);
char*       nz_file_read(const char* path);
bool        nz_file_exists(const char* path);
void        nz_file_write_bytes(const char* path, NzIntArray* bytes, int32_t mode);
NzIntArray* nz_file_read_bytes(const char* path);
int32_t     nz_file_size(const char* path);
int32_t     nz_char_code(const char* s, int32_t index); /* unsigned byte at index */
char*       nz_from_char_code(int32_t code);            /* 1-char string */

/* ---- Exceptions (setjmp / longjmp) ---- */
void*       nz_try_push(void);
void        nz_try_end(void);
void        nz_throw(const char* msg);
const char* nz_caught_message(void);

/* ---- Pseudo-random (LCG) ---- */
void     nz_rand_seed(int32_t seed);
int32_t  nz_rand(void);
double   nz_rand_double(void);
int32_t  nz_rand_range(int32_t lo, int32_t hi);

typedef void* (*NzMethodPtr)(void*, ...);
typedef struct {
    const char*   class_name;
    int32_t       method_count;
    NzMethodPtr*  methods;
} NzVTable;

#ifdef __cplusplus
}
#endif
#endif
