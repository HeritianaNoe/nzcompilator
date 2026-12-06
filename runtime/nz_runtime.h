#ifndef NZ_RUNTIME_H
#define NZ_RUNTIME_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---------- Dynamic array of int (int[]) ---------- */
typedef struct {
    int32_t* data;
    int32_t  length;
    int32_t  capacity;
} NzIntArray;

NzIntArray* nz_int_array_new(void);
void        nz_int_array_push(NzIntArray* a, int32_t value);
int32_t     nz_int_array_get(NzIntArray* a, int32_t index);
void        nz_int_array_set(NzIntArray* a, int32_t index, int32_t value);
int32_t     nz_int_array_length(NzIntArray* a);
bool        nz_int_array_is_empty(NzIntArray* a);
void        nz_int_array_free(NzIntArray* a);

/* ---------- String helpers ---------- */
char* nz_str_concat(const char* a, const char* b);
char* nz_str_from_int(int32_t v);
char* nz_str_from_double(double v);
char* nz_str_from_bool(bool v);

/* ---------- write / print with simple formatting ---------- */
void nz_write_str(const char* s);
void nz_write_int(int32_t v);
void nz_write_double(double v);
void nz_write_bool(bool v);

/* Generic write used by codegen for interpolated strings */
void nz_write(const char* s);

#ifdef __cplusplus
}
#endif

#endif /* NZ_RUNTIME_H */
