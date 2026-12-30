#ifndef NZ_ZIP_H
#define NZ_ZIP_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifdef _WIN32
#  ifdef NZZIP_EXPORTS
#    define NZZIP_API __declspec(dllexport)
#  else
#    define NZZIP_API __declspec(dllimport)
#  endif
#else
#  define NZZIP_API __attribute__((visibility("default")))
#endif

NZZIP_API int     nz_zip_available(void);
NZZIP_API const char* nz_zip_last_error(void);

NZZIP_API int     nz_zip_writer_open(const char* path);
NZZIP_API int     nz_zip_writer_add_mem(int handle, const char* entryName, const char* data);
NZZIP_API int     nz_zip_writer_add_file(int handle, const char* entryName, const char* filePath);
NZZIP_API int     nz_zip_writer_close(int handle);

NZZIP_API int     nz_zip_reader_open(const char* path);
NZZIP_API int     nz_zip_reader_count(int handle);
NZZIP_API char*   nz_zip_reader_name(int handle, int index);
NZZIP_API int     nz_zip_reader_size(int handle, const char* entryName);
NZZIP_API char*   nz_zip_reader_read_string(int handle, const char* entryName);
NZZIP_API int64_t* nz_zip_reader_read_bytes(int handle, const char* entryName, int64_t* out_len);
NZZIP_API void    nz_zip_reader_close(int handle);

#ifdef __cplusplus
}
#endif

#endif
