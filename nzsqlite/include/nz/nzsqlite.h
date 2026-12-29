/**
 * nzsqlite — C ABI for NZ SQLite package (nz.sqlite).
 *
 * Backend: SQLite amalgamation (public domain).
 * Integer handles so NZ `int` (i64) can hold opaque pointers.
 */
#ifndef NZ_SQLITE_H
#define NZ_SQLITE_H

#include <stdint.h>
#include <stddef.h>

#ifdef _WIN32
#  ifdef NZSQLITE_EXPORTS
#    define NZ_API __declspec(dllexport)
#  else
#    define NZ_API __declspec(dllimport)
#  endif
#else
#  define NZ_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

NZ_API int     nz_sqlite_available(void);

NZ_API int64_t nz_db_open_handle(const char* path);
NZ_API void    nz_db_close_handle(int64_t db);
NZ_API int     nz_db_exec_handle(int64_t db, const char* sql);
NZ_API int     nz_db_exec_params_handle(int64_t db, const char* sql, void* params_array /* NzStrArray* */);
NZ_API const char* nz_db_last_error_handle(int64_t db);
NZ_API int64_t nz_db_last_insert_id_handle(int64_t db);
NZ_API int64_t nz_db_changes_handle(int64_t db);

NZ_API int64_t nz_stmt_query_handle(int64_t db, const char* sql);
NZ_API int64_t nz_stmt_query_params_handle(int64_t db, const char* sql, void* params_array);
NZ_API int     nz_stmt_next_handle(int64_t stmt);
NZ_API void    nz_stmt_close_handle(int64_t stmt);
NZ_API int64_t nz_stmt_column_count_handle(int64_t stmt);
NZ_API const char* nz_stmt_column_name_handle(int64_t stmt, int64_t col);
NZ_API const char* nz_stmt_get_string_handle(int64_t stmt, int64_t col);
NZ_API int64_t nz_stmt_get_int_handle(int64_t stmt, int64_t col);
NZ_API double  nz_stmt_get_double_handle(int64_t stmt, int64_t col);
NZ_API int     nz_stmt_is_null_handle(int64_t stmt, int64_t col);

#ifdef __cplusplus
}
#endif

#endif /* NZ_SQLITE_H */
