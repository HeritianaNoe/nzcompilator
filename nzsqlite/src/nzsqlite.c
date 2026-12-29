/**
 * nzsqlite — thin C wrapper around SQLite amalgamation for NZ.
 */
#include "sqlite3.h"
#include "nz/nzsqlite.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>

/* Minimal NzStrArray layout matching runtime (data + length). */
typedef struct {
    int32_t refcount;
    void (*destroy)(void*);
} NzObjectHdr;

typedef struct {
    NzObjectHdr header;
    char**      data;
    int64_t     length;
    int64_t     capacity;
} NzStrArray;

typedef struct {
    sqlite3* db;
    char*    last_error;   /* owned strdup */
} NzDb;

typedef struct {
    sqlite3_stmt* stmt;
    NzDb*         owner;
    int           finished;
} NzStmt;

static void set_error(NzDb* d, const char* msg) {
    if (!d) return;
    free(d->last_error);
    d->last_error = msg ? strdup(msg) : NULL;
}

static void set_error_from_db(NzDb* d) {
    if (!d || !d->db) return;
    set_error(d, sqlite3_errmsg(d->db));
}

static NzDb* db_from(int64_t h) { return (NzDb*)(intptr_t)h; }
static NzStmt* st_from(int64_t h) { return (NzStmt*)(intptr_t)h; }

int nz_sqlite_available(void) { return 1; }

int64_t nz_db_open_handle(const char* path) {
    if (!path) return 0;
    NzDb* d = (NzDb*)calloc(1, sizeof(NzDb));
    if (!d) return 0;
    int rc = sqlite3_open(path, &d->db);
    if (rc != SQLITE_OK) {
        if (d->db) {
            set_error_from_db(d);
            sqlite3_close(d->db);
        } else {
            set_error(d, "sqlite3_open failed");
        }
        free(d->last_error);
        free(d);
        return 0;
    }
    /* Reasonable defaults for app use */
    sqlite3_exec(d->db, "PRAGMA foreign_keys = ON;", NULL, NULL, NULL);
    return (int64_t)(intptr_t)d;
}

void nz_db_close_handle(int64_t db) {
    NzDb* d = db_from(db);
    if (!d) return;
    if (d->db) {
        sqlite3_close(d->db);
        d->db = NULL;
    }
    free(d->last_error);
    free(d);
}

static int bind_params(sqlite3_stmt* stmt, NzStrArray* params) {
    if (!params) return SQLITE_OK;
    int n = (int)params->length;
    for (int i = 0; i < n; i++) {
        const char* v = params->data[i];
        int rc;
        if (!v) {
            rc = sqlite3_bind_null(stmt, i + 1);
        } else {
            rc = sqlite3_bind_text(stmt, i + 1, v, -1, SQLITE_TRANSIENT);
        }
        if (rc != SQLITE_OK) return rc;
    }
    return SQLITE_OK;
}

int nz_db_exec_handle(int64_t db, const char* sql) {
    NzDb* d = db_from(db);
    if (!d || !d->db || !sql) return 1;
    char* err = NULL;
    int rc = sqlite3_exec(d->db, sql, NULL, NULL, &err);
    if (rc != SQLITE_OK) {
        set_error(d, err ? err : sqlite3_errmsg(d->db));
        sqlite3_free(err);
        return 1;
    }
    set_error(d, NULL);
    return 0;
}

int nz_db_exec_params_handle(int64_t db, const char* sql, void* params_array) {
    NzDb* d = db_from(db);
    if (!d || !d->db || !sql) return 1;
    sqlite3_stmt* stmt = NULL;
    int rc = sqlite3_prepare_v2(d->db, sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        set_error_from_db(d);
        return 1;
    }
    rc = bind_params(stmt, (NzStrArray*)params_array);
    if (rc != SQLITE_OK) {
        set_error(d, sqlite3_errmsg(d->db));
        sqlite3_finalize(stmt);
        return 1;
    }
    rc = sqlite3_step(stmt);
    if (rc != SQLITE_DONE && rc != SQLITE_ROW) {
        set_error(d, sqlite3_errmsg(d->db));
        sqlite3_finalize(stmt);
        return 1;
    }
    /* Drain extra statements if any (simple: only first statement) */
    while (rc == SQLITE_ROW) rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    set_error(d, NULL);
    return 0;
}

const char* nz_db_last_error_handle(int64_t db) {
    NzDb* d = db_from(db);
    if (!d) return "invalid database";
    if (d->last_error) return d->last_error;
    if (d->db) return sqlite3_errmsg(d->db);
    return "";
}

int64_t nz_db_last_insert_id_handle(int64_t db) {
    NzDb* d = db_from(db);
    if (!d || !d->db) return 0;
    return (int64_t)sqlite3_last_insert_rowid(d->db);
}

int64_t nz_db_changes_handle(int64_t db) {
    NzDb* d = db_from(db);
    if (!d || !d->db) return 0;
    return (int64_t)sqlite3_changes(d->db);
}

static int64_t prepare_stmt(NzDb* d, const char* sql, NzStrArray* params) {
    if (!d || !d->db || !sql) return 0;
    sqlite3_stmt* stmt = NULL;
    int rc = sqlite3_prepare_v2(d->db, sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        set_error_from_db(d);
        return 0;
    }
    rc = bind_params(stmt, params);
    if (rc != SQLITE_OK) {
        set_error(d, sqlite3_errmsg(d->db));
        sqlite3_finalize(stmt);
        return 0;
    }
    NzStmt* s = (NzStmt*)calloc(1, sizeof(NzStmt));
    if (!s) {
        sqlite3_finalize(stmt);
        return 0;
    }
    s->stmt = stmt;
    s->owner = d;
    s->finished = 0;
    return (int64_t)(intptr_t)s;
}

int64_t nz_stmt_query_handle(int64_t db, const char* sql) {
    return prepare_stmt(db_from(db), sql, NULL);
}

int64_t nz_stmt_query_params_handle(int64_t db, const char* sql, void* params_array) {
    return prepare_stmt(db_from(db), sql, (NzStrArray*)params_array);
}

int nz_stmt_next_handle(int64_t stmt) {
    NzStmt* s = st_from(stmt);
    if (!s || !s->stmt || s->finished) return 0;
    int rc = sqlite3_step(s->stmt);
    if (rc == SQLITE_ROW) return 1;
    s->finished = 1;
    if (rc == SQLITE_DONE) return 0;
    if (s->owner) set_error(s->owner, sqlite3_errmsg(s->owner->db));
    return -1;
}

void nz_stmt_close_handle(int64_t stmt) {
    NzStmt* s = st_from(stmt);
    if (!s) return;
    if (s->stmt) {
        sqlite3_finalize(s->stmt);
        s->stmt = NULL;
    }
    free(s);
}

int64_t nz_stmt_column_count_handle(int64_t stmt) {
    NzStmt* s = st_from(stmt);
    if (!s || !s->stmt) return 0;
    return (int64_t)sqlite3_column_count(s->stmt);
}

const char* nz_stmt_column_name_handle(int64_t stmt, int64_t col) {
    NzStmt* s = st_from(stmt);
    if (!s || !s->stmt) return "";
    const char* n = sqlite3_column_name(s->stmt, (int)col);
    return n ? n : "";
}

const char* nz_stmt_get_string_handle(int64_t stmt, int64_t col) {
    NzStmt* s = st_from(stmt);
    if (!s || !s->stmt) return "";
    const unsigned char* t = sqlite3_column_text(s->stmt, (int)col);
    return t ? (const char*)t : "";
}

int64_t nz_stmt_get_int_handle(int64_t stmt, int64_t col) {
    NzStmt* s = st_from(stmt);
    if (!s || !s->stmt) return 0;
    return (int64_t)sqlite3_column_int64(s->stmt, (int)col);
}

double nz_stmt_get_double_handle(int64_t stmt, int64_t col) {
    NzStmt* s = st_from(stmt);
    if (!s || !s->stmt) return 0.0;
    return sqlite3_column_double(s->stmt, (int)col);
}

int nz_stmt_is_null_handle(int64_t stmt, int64_t col) {
    NzStmt* s = st_from(stmt);
    if (!s || !s->stmt) return 1;
    return sqlite3_column_type(s->stmt, (int)col) == SQLITE_NULL ? 1 : 0;
}
