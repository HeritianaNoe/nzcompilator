/**
 * nzzip — ZIP read/write for NZ, powered by miniz (public domain).
 */
#include "nz/nzzip.h"

/* Use the full miniz archive + stdio APIs. */
#include "../../third_party/miniz/miniz.h"
/* Amalgamate the implementation once. */
#include "../../third_party/miniz/miniz.c"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#define MAX_HANDLES 64

typedef struct {
    int used;
    mz_zip_archive zip;
    int is_writer;
    char path[1024];
} ZipHandle;

static ZipHandle g_handles[MAX_HANDLES];
static char g_last_error[512] = "";

static void set_err(const char* msg) {
    if (!msg) msg = "unknown error";
    strncpy(g_last_error, msg, sizeof(g_last_error) - 1);
    g_last_error[sizeof(g_last_error) - 1] = '\0';
}

static int alloc_handle(void) {
    for (int i = 1; i < MAX_HANDLES; ++i) {
        if (!g_handles[i].used) {
            memset(&g_handles[i], 0, sizeof(ZipHandle));
            g_handles[i].used = 1;
            return i;
        }
    }
    set_err("too many open zip handles");
    return 0;
}

static ZipHandle* get_handle(int h) {
    if (h <= 0 || h >= MAX_HANDLES || !g_handles[h].used) return NULL;
    return &g_handles[h];
}

NZZIP_API int nz_zip_available(void) { return 1; }

NZZIP_API const char* nz_zip_last_error(void) { return g_last_error; }

NZZIP_API int nz_zip_writer_open(const char* path) {
    if (!path || !path[0]) { set_err("empty path"); return 0; }
    int h = alloc_handle();
    if (!h) return 0;
    ZipHandle* zh = &g_handles[h];
    zh->is_writer = 1;
    strncpy(zh->path, path, sizeof(zh->path) - 1);
    memset(&zh->zip, 0, sizeof(zh->zip));
    if (!mz_zip_writer_init_file(&zh->zip, path, 0)) {
        set_err(mz_zip_get_error_string(mz_zip_get_last_error(&zh->zip)));
        zh->used = 0;
        return 0;
    }
    return h;
}

NZZIP_API int nz_zip_writer_add_mem(int handle, const char* entryName, const char* data) {
    ZipHandle* zh = get_handle(handle);
    if (!zh || !zh->is_writer) { set_err("invalid writer handle"); return 0; }
    if (!entryName) { set_err("null entry name"); return 0; }
    if (!data) data = "";
    size_t len = strlen(data);
    if (!mz_zip_writer_add_mem(&zh->zip, entryName, data, len, MZ_DEFAULT_COMPRESSION)) {
        set_err(mz_zip_get_error_string(mz_zip_get_last_error(&zh->zip)));
        return 0;
    }
    return 1;
}

NZZIP_API int nz_zip_writer_add_file(int handle, const char* entryName, const char* filePath) {
    ZipHandle* zh = get_handle(handle);
    if (!zh || !zh->is_writer) { set_err("invalid writer handle"); return 0; }
    if (!entryName || !filePath) { set_err("null argument"); return 0; }
    if (!mz_zip_writer_add_file(&zh->zip, entryName, filePath, NULL, 0, MZ_DEFAULT_COMPRESSION)) {
        set_err(mz_zip_get_error_string(mz_zip_get_last_error(&zh->zip)));
        return 0;
    }
    return 1;
}

NZZIP_API int nz_zip_writer_close(int handle) {
    ZipHandle* zh = get_handle(handle);
    if (!zh || !zh->is_writer) { set_err("invalid writer handle"); return 0; }
    int ok = mz_zip_writer_finalize_archive(&zh->zip) && mz_zip_writer_end(&zh->zip);
    if (!ok) set_err(mz_zip_get_error_string(mz_zip_get_last_error(&zh->zip)));
    zh->used = 0;
    return ok ? 1 : 0;
}

NZZIP_API int nz_zip_reader_open(const char* path) {
    if (!path || !path[0]) { set_err("empty path"); return 0; }
    int h = alloc_handle();
    if (!h) return 0;
    ZipHandle* zh = &g_handles[h];
    zh->is_writer = 0;
    strncpy(zh->path, path, sizeof(zh->path) - 1);
    memset(&zh->zip, 0, sizeof(zh->zip));
    if (!mz_zip_reader_init_file(&zh->zip, path, 0)) {
        set_err(mz_zip_get_error_string(mz_zip_get_last_error(&zh->zip)));
        zh->used = 0;
        return 0;
    }
    return h;
}

NZZIP_API int nz_zip_reader_count(int handle) {
    ZipHandle* zh = get_handle(handle);
    if (!zh || zh->is_writer) return 0;
    return (int)mz_zip_reader_get_num_files(&zh->zip);
}

NZZIP_API char* nz_zip_reader_name(int handle, int index) {
    ZipHandle* zh = get_handle(handle);
    if (!zh || zh->is_writer) return NULL;
    char name[512];
    if (!mz_zip_reader_get_filename(&zh->zip, (mz_uint)index, name, sizeof(name))) {
        set_err("cannot get filename");
        return NULL;
    }
    size_t n = strlen(name) + 1;
    char* out = (char*)malloc(n);
    if (out) memcpy(out, name, n);
    return out;
}

NZZIP_API int nz_zip_reader_size(int handle, const char* entryName) {
    ZipHandle* zh = get_handle(handle);
    if (!zh || zh->is_writer || !entryName) return -1;
    int idx = mz_zip_reader_locate_file(&zh->zip, entryName, NULL, 0);
    if (idx < 0) return -1;
    mz_zip_archive_file_stat st;
    if (!mz_zip_reader_file_stat(&zh->zip, (mz_uint)idx, &st)) return -1;
    return (int)st.m_uncomp_size;
}

NZZIP_API char* nz_zip_reader_read_string(int handle, const char* entryName) {
    ZipHandle* zh = get_handle(handle);
    if (!zh || zh->is_writer || !entryName) { set_err("bad args"); return NULL; }
    size_t size = 0;
    void* p = mz_zip_reader_extract_file_to_heap(&zh->zip, entryName, &size, 0);
    if (!p) {
        set_err(mz_zip_get_error_string(mz_zip_get_last_error(&zh->zip)));
        return NULL;
    }
    char* out = (char*)malloc(size + 1);
    if (!out) { mz_free(p); return NULL; }
    memcpy(out, p, size);
    out[size] = '\0';
    mz_free(p);
    return out;
}

NZZIP_API int64_t* nz_zip_reader_read_bytes(int handle, const char* entryName, int64_t* out_len) {
    if (out_len) *out_len = 0;
    ZipHandle* zh = get_handle(handle);
    if (!zh || zh->is_writer || !entryName) { set_err("bad args"); return NULL; }
    size_t size = 0;
    void* p = mz_zip_reader_extract_file_to_heap(&zh->zip, entryName, &size, 0);
    if (!p) {
        set_err(mz_zip_get_error_string(mz_zip_get_last_error(&zh->zip)));
        return NULL;
    }
    int64_t* arr = (int64_t*)malloc(sizeof(int64_t) * size);
    if (!arr) { mz_free(p); return NULL; }
    const unsigned char* b = (const unsigned char*)p;
    for (size_t i = 0; i < size; ++i) arr[i] = b[i];
    mz_free(p);
    if (out_len) *out_len = (int64_t)size;
    return arr;
}

NZZIP_API void nz_zip_reader_close(int handle) {
    ZipHandle* zh = get_handle(handle);
    if (!zh || zh->is_writer) return;
    mz_zip_reader_end(&zh->zip);
    zh->used = 0;
}
