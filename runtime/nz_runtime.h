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
