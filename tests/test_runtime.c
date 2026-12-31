/* Runtime tests (no LLVM needed). Built with -fsanitize=address,undefined or thread in the "sanitizers" CI job.
 * Sections: basics, refcount / allocator, threads + exceptions, rand, Unicode, HTTP (dechunk + recv), Process. */
#include "nz_runtime.h"
#include <setjmp.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#ifndef _WIN32
#include <unistd.h>
#include <signal.h>
#include <time.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <sys/stat.h>
#define NZ_SETJMP(env) _setjmp(env)
#else
#define NZ_SETJMP(env) setjmp(env)
#endif

static int g_fail = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)
#define CHECK_STR(got, want) do { char* _g = (char*)(got); ++g_checks; \
    if (!_g || strcmp(_g, (want)) != 0) { fprintf(stderr, "FAIL %s:%d: %s -> \"%s\", want \"%s\"\n", __FILE__, __LINE__, #got, _g ? _g : "(null)", (want)); ++g_fail; } \
    free(_g); } while (0)

/* ------------------------------------------------------------------ basics (the original checks) */
static int expect_number_format(void) {
    jmp_buf* env = (jmp_buf*)nz_try_push();
    if (NZ_SETJMP(*env) == 0) {
        (void)nz_parse_int_base("102", 2);
        nz_try_end();
        return 0;
    }
    const char* message = nz_caught_message();
    int ok = message && strstr(message, "NumberFormatException") != NULL;
    nz_try_end();
    return ok;
}

static int expect_overflow(const char* text) {
    jmp_buf* env = (jmp_buf*)nz_try_push();
    if (NZ_SETJMP(*env) == 0) {
        (void)nz_parse_int(text);
        nz_try_end();
        return 0;
    }
    const char* message = nz_caught_message();
    int ok = message && strstr(message, "NumberFormatException") != NULL;
    nz_try_end();
    return ok;
}

static void test_basics(void) {
    CHECK(nz_parse_int("42") == 42);
    CHECK(nz_parse_int_base("1010", 2) == 10);
    CHECK(nz_parse_int_base("17", 8) == 15);
    CHECK(nz_parse_int_base("42", 10) == 42);
    CHECK(nz_parse_int_base("FF", 16) == 255);
    CHECK_STR(nz_str_trim("  NZ compiler  "), "NZ compiler");
    char* t = nz_str_trim(" \t\r\n"); CHECK(nz_str_is_empty(t)); free(t);
    CHECK(expect_number_format());

    /* int is 64-bit */
    CHECK(nz_parse_int("2147483648") == INT64_C(2147483648));
    CHECK(nz_parse_int("9223372036854775807") == INT64_MAX);
    CHECK(nz_parse_int("-9223372036854775808") == INT64_MIN);
    CHECK(expect_overflow("9223372036854775808"));
    CHECK(expect_overflow("-9223372036854775809"));
    CHECK_STR(nz_to_hex_string(INT64_C(0x100000000)), "100000000");
    CHECK_STR(nz_to_hex_string(-1), "ffffffffffffffff");
    CHECK_STR(nz_to_octal_string(-1), "1777777777777777777777");
    CHECK_STR(nz_to_binary_string(INT64_C(1) << 32), "100000000000000000000000000000000");
    CHECK_STR(nz_int_to_base(INT64_MIN, 16), "-8000000000000000");
    CHECK(nz_parse_bool("true") == true);
    CHECK(nz_parse_bool("FALSE") == false);
    CHECK(nz_parse_bool(" True ") == true);
    CHECK(nz_double_to_int(12.30987) == 12);
    CHECK(nz_double_to_int(-3.9) == -3);
    CHECK(nz_double_to_int(0.0) == 0);
    for (int i = 0; i < 200; ++i) {
        int64_t wide = nz_rand_range(-4000000000LL, 4000000000LL);
        CHECK(wide >= -4000000000LL && wide <= 4000000000LL);
        CHECK(nz_rand_range(INT64_MAX - 1, INT64_MAX) >= INT64_MAX - 1);
    }
    (void)nz_rand_range(INT64_MIN, INT64_MAX);

    NzIntArray* nums = nz_int_array_new();           /* Python-style remove(value): only the first match */
    nz_int_array_push(nums, 10); nz_int_array_push(nums, 20); nz_int_array_push(nums, 20);
    nz_int_array_remove_value(nums, 20);
    CHECK(nz_int_array_length(nums) == 2 && nz_int_array_get(nums, 1) == 20);
    nz_int_array_free(nums);

    NzStrArray* words = nz_str_array_new();
    nz_str_array_push(words, "NZ"); nz_str_array_push(words, "Python"); nz_str_array_push(words, "Python");
    nz_str_array_remove_value(words, "Python");
    CHECK(nz_str_array_length(words) == 2);
    CHECK_STR((char*)nz_str_array_get(words, 1), "Python");
    /* set() must safely handle replacement and self-aliasing without leaking the old value. */
    nz_str_array_set(words, 0, "NZ-lang");
    CHECK_STR((char*)nz_str_array_get(words, 0), "NZ-lang");
    const char* alias = (const char*)words->data[0];
    nz_str_array_set(words, 0, alias);
    CHECK_STR((char*)nz_str_array_get(words, 0), "NZ-lang");
    nz_release((NzObject*)words);
}

/* ------------------------------------------------------------------ reference counting + allocator */
typedef struct { NzObject* obj; int iters; } RcArg;
static void rc_worker(void* p) {
    RcArg* a = (RcArg*)p;
    for (int i = 0; i < a->iters; ++i) { nz_retain(a->obj); nz_release(a->obj); }
}
static void rc_drop(void* p) { nz_release((NzObject*)p); }

#define NT 8
static void run_threads(void (*fn)(void*), void** args, int n) {
    void* th[NT];
    for (int i = 0; i < n; ++i) { th[i] = nz_thread_new(fn, args[i]); nz_thread_start(th[i]); }
    for (int i = 0; i < n; ++i) nz_thread_wait(th[i]);
    for (int i = 0; i < n; ++i) CHECK(!nz_thread_is_alive(th[i]));
}

static void test_refcount(void) {
    long a0 = nz_gc_alloc_count(), f0 = nz_gc_free_count(), live0 = nz_gc_live_bytes();

    /* 1. concurrent retain/release pairs never lose an update: the count comes back to 1 */
    NzIntArray* arr = nz_int_array_new();
    CHECK(arr->header.refcount == 1);
    RcArg ra = { (NzObject*)arr, 20000 };
    void* args[NT];
    for (int i = 0; i < NT; ++i) args[i] = &ra;
    run_threads(rc_worker, args, NT);
    CHECK(arr->header.refcount == 1);
    nz_release((NzObject*)arr);
    CHECK(nz_gc_alloc_count() - a0 == 1 && nz_gc_free_count() - f0 == 1);

    /* 2. N references dropped by N threads (+ the owner): destroyed exactly once, by whoever drops last */
    NzStrArray* sa = nz_str_array_new();
    nz_str_array_push(sa, "x");
    for (int i = 0; i < NT; ++i) nz_retain((NzObject*)sa);
    void* th[NT];
    for (int i = 0; i < NT; ++i) { th[i] = nz_thread_new(rc_drop, sa); nz_thread_start(th[i]); }
    nz_release((NzObject*)sa);                       /* the owner's own reference */
    for (int i = 0; i < NT; ++i) nz_thread_wait(th[i]);
    CHECK(nz_gc_alloc_count() - a0 == 2 && nz_gc_free_count() - f0 == 2);
    CHECK(nz_gc_live_bytes() == live0);              /* every counted byte came back */
    CHECK(nz_gc_peak_bytes() >= (long)sizeof(NzIntArray));

    nz_retain(NULL); nz_release(NULL);               /* NULL is a no-op */
}

#ifndef _WIN32
/* Releasing an object whose count is already 0 is a caller bug: abort instead of corrupting the heap.
 * Runs in a forked child, before any thread exists. */
static void test_refcount_underflow(void) {
    for (int mode = 0; mode < 2; ++mode) {
        pid_t pid = fork();
        if (pid == 0) {
            if (!freopen("/dev/null", "w", stderr)) _exit(1);   /* the abort message is expected */
            NzObject o; memset(&o, 0, sizeof o);
            if (mode == 0) nz_release(&o); else nz_retain(&o);
            _exit(0);                                /* not reached */
        }
        int st = 0; waitpid(pid, &st, 0);
        CHECK(WIFSIGNALED(st) && WTERMSIG(st) == SIGABRT);
    }
}
#endif

/* ------------------------------------------------------------------ threads + exceptions */
static volatile int g_thread_caught = 0;
static void thr_uncaught(void* p) { (void)p; nz_throw("ThreadException: boom"); }
static void thr_caught(void* p) {
    (void)p;
    jmp_buf* env = (jmp_buf*)nz_try_push();
    if (NZ_SETJMP(*env) == 0) { nz_throw_kind("MyException", "inside"); nz_try_end(); }
    else { g_thread_caught = strcmp(nz_caught_kind(), "MyException") == 0 && strcmp(nz_caught_message(), "inside") == 0; nz_try_end(); }
}
static void thr_nested(void* p) {                    /* deep try nesting inside a thread, thrown from the bottom */
    int depth = *(int*)p;
    volatile int caught = 0;
    for (volatile int i = 0; i < depth; ++i) {
        jmp_buf* env = (jmp_buf*)nz_try_push();
        if (NZ_SETJMP(*env) != 0) { caught = 1; nz_try_end(); break; }
    }
    if (!caught) { nz_throw("deep"); }
    g_thread_caught = caught;
}

static void test_thread_exceptions(void) {
    /* an exception nobody catches ends only its own thread: the process (and main's try stack) survives */
    void* t = nz_thread_new(thr_uncaught, NULL);
    nz_thread_start(t);
    nz_thread_wait(t);
    CHECK(!nz_thread_is_alive(t));
    CHECK(expect_number_format());                   /* main's try stack is intact */

    g_thread_caught = 0;
    t = nz_thread_new(thr_caught, NULL); nz_thread_start(t); nz_thread_wait(t);
    CHECK(g_thread_caught == 1);

    int depth = 3000;                                /* the old limit was 64 */
    g_thread_caught = 0;
    t = nz_thread_new(thr_nested, &depth); nz_thread_start(t); nz_thread_wait(t);
    CHECK(g_thread_caught == 1);

    /* several failing threads at once, then wait-all returns */
    void* many[4];
    for (int i = 0; i < 4; ++i) { many[i] = nz_thread_new(thr_uncaught, NULL); nz_thread_start(many[i]); }
    nz_threads_wait_all();
    for (int i = 0; i < 4; ++i) CHECK(!nz_thread_is_alive(many[i]));

    /* kind rules */
    CHECK(nz_exception_matches("FileException", "IOException"));
    CHECK(!nz_exception_matches("DivisionByZeroException", "IOException"));
    CHECK(nz_exception_matches("AnyException", "Exception"));
}

/* ------------------------------------------------------------------ pseudo-random */
typedef struct { int ok; } RandRes;
static void rand_worker(void* p) {
    RandRes* r = (RandRes*)p; r->ok = 1;
    for (int i = 0; i < 50000; ++i) { int32_t v = nz_rand_range(-5, 5); if (v < -5 || v > 5) r->ok = 0; }
}
static void test_rand(void) {
    nz_rand_seed(42); int32_t a1 = nz_rand(), a2 = nz_rand();
    nz_rand_seed(42); CHECK(nz_rand() == a1 && nz_rand() == a2);
    CHECK(a1 >= 0 && a2 >= 0);
    RandRes res[4]; void* args[4];
    for (int i = 0; i < 4; ++i) args[i] = &res[i];
    run_threads(rand_worker, args, 4);               /* TSan: the generator state is shared */
    for (int i = 0; i < 4; ++i) CHECK(res[i].ok);
}

/* ------------------------------------------------------------------ Unicode (UTF-8) */
static int valid_utf8(const unsigned char* s) {
    while (*s) {
        int n = *s < 0x80 ? 1 : (*s >> 5) == 6 ? 2 : (*s >> 4) == 14 ? 3 : (*s >> 3) == 30 ? 4 : 0;
        if (!n) return 0;
        for (int i = 1; i < n; ++i) if ((s[i] & 0xC0) != 0x80) return 0;
        s += n;
    }
    return 1;
}

static void test_unicode(void) {
    const char* text = "h\xC3\xA9llo w\xC3\xB6rld \xE2\x82\xAC \xF0\x9F\x98\x80";   /* héllo wörld € 😀 */
    CHECK_STR(nz_str_dup(text), text);
    CHECK_STR(nz_str_concat("\xC3\xA9", "\xE2\x82\xAC"), "\xC3\xA9\xE2\x82\xAC");
    CHECK(nz_str_length("\xC3\xA9") == 1 && nz_byte_length("\xC3\xA9") == 2);           /* length counts characters */
    CHECK_STR(nz_str_to_upper("h\xC3\xA9llo"), "H\xC3\xA9LLO");                      /* non-ASCII bytes untouched */
    CHECK_STR(nz_str_to_lower("H\xC3\x89LLO"), "h\xC3\x89llo");
    CHECK(nz_str_contains(text, "\xE2\x82\xAC") && nz_str_starts_with(text, "h\xC3\xA9"));
    CHECK(nz_str_ends_with(text, "\xF0\x9F\x98\x80") && nz_str_index_of(text, "\xE2\x82\xAC") == 12);
    CHECK_STR(nz_str_replace_all(text, "\xC3\xB6", "oe"), "h\xC3\xA9llo woerld \xE2\x82\xAC \xF0\x9F\x98\x80");
    CHECK_STR(nz_str_trim("  \xC3\xA9  "), "\xC3\xA9");

    NzStrArray* parts = nz_str_split("a\xE2\x82\xAC" "b\xE2\x82\xAC" "c", "\xE2\x82\xAC");
    CHECK(nz_str_array_length(parts) == 3);
    CHECK_STR((char*)nz_str_array_get(parts, 1), "b");
    char* joined = nz_str_join(parts, "\xC3\xA9");
    CHECK(joined && strcmp(joined, "a\xC3\xA9" "b\xC3\xA9" "c") == 0); free(joined);
    nz_release((NzObject*)parts);

    /* padding with a multi-byte character never cuts it in half */
    char* l = nz_str_pad_left("x", 3, "\xC3\xA9");
    CHECK(l && valid_utf8((unsigned char*)l) && strcmp(l, "\xC3\xA9\xC3\xA9x") == 0); free(l);
    char* r = nz_str_pad_right("x", 2, "\xE2\x82\xAC");
    CHECK(r && valid_utf8((unsigned char*)r) && strcmp(r, "x\xE2\x82\xAC") == 0); free(r);
    CHECK_STR(nz_str_substring2(text, 1, 5), "\xC3\xA9llo");
    CHECK_STR(nz_str_char_at(text, 14), "\xF0\x9F\x98\x80");
    CHECK_STR(nz_str_right(text, 3), "\xE2\x82\xAC \xF0\x9F\x98\x80");
    CHECK_STR(nz_str_pad_left("ab", 5, "0"), "000ab");
    CHECK_STR(nz_str_pad_right("ab", 5, "xy"), "abxyx");

    /* code points: 0..255 stay one raw byte (byte API), larger ones become UTF-8, invalid ones U+FFFD */
    CHECK_STR(nz_from_char_code(0x41), "A");
    CHECK_STR(nz_from_char_code(0x20AC), "\xE2\x82\xAC");
    CHECK_STR(nz_from_char_code(0x1F600), "\xF0\x9F\x98\x80");
    CHECK_STR(nz_from_char_code(0xD800), "\xEF\xBF\xBD");
    CHECK_STR(nz_from_char_code(0x110000), "\xEF\xBF\xBD");
    CHECK(nz_char_code("\xC3\xA9", 0) == 0xC3 && nz_char_code("\xC3\xA9", 1) == 0xA9 && nz_char_code("a", 5) == 0);

    NzStrArray* arr = nz_str_array_new();             /* copies are independent and NUL-terminated */
    nz_str_array_push(arr, text);
    CHECK_STR((char*)nz_str_array_get(arr, 0), text);
    nz_release((NzObject*)arr);
}

/* ------------------------------------------------------------------ HTTP: dechunk */
static void dechunk_is(const char* in, const char* want) {
    char* got = nz_http_dechunk(in);
    ++g_checks;
    if (!got || strcmp(got, want) != 0) { fprintf(stderr, "FAIL dechunk(\"%s\") -> \"%s\", want \"%s\"\n", in ? in : "(null)", got ? got : "(null)", want); ++g_fail; }
    free(got);
}

static void test_dechunk(void) {
    dechunk_is("5\r\nhello\r\n0\r\n\r\n", "hello");
    dechunk_is("3;ext=1\r\nabc\r\n2\r\nde\r\n0\r\n\r\n", "abcde");        /* chunk extension */
    dechunk_is("A\r\n0123456789\r\n0\r\n\r\n", "0123456789");              /* upper-case hex */
    dechunk_is("a\r\n0123456789\r\n0\r\n\r\n", "0123456789");
    dechunk_is("1\r\na\r\n0\r\nTrailer: x\r\n\r\n", "a");                  /* trailers ignored */
    dechunk_is("9\r\nA\r\n0\r\n\r\nB\r\n0\r\n\r\n", "A\r\n0\r\n\r\nB");     /* fake terminator inside the data */
    dechunk_is("5\r\nhel", "hel");                                         /* truncated data */
    dechunk_is("5\r\n", "");
    dechunk_is("5", "");                                                   /* truncated size line */
    dechunk_is("", "");
    dechunk_is(NULL, "");
    dechunk_is("0x5\r\nhello\r\n0\r\n\r\n", "");                           /* "0x" prefix is not a chunk size */
    dechunk_is("-1\r\nxx", "");                                            /* sign */
    dechunk_is("  5\r\nhello\r\n0\r\n\r\n", "");                           /* leading blanks */
    dechunk_is("+5\r\nhello\r\n0\r\n\r\n", "");
    dechunk_is("zz\r\nhello", "");                                         /* not hex */
    dechunk_is("FFFFFFFFFFFFFFFFFFFFFFFF\r\nabc", "");                     /* size overflows size_t */
    dechunk_is("7fffffff\r\nabc", "abc");                                  /* huge size, short data */
    dechunk_is("3\r\nabcXX2\r\nde\r\n0\r\n\r\n", "abc");                   /* data not followed by CRLF */
    dechunk_is("2\r\nab\r\n0\r\n", "ab");                                  /* no final blank line */
}

/* ------------------------------------------------------------------ HTTP: recv over a socket pair */
#ifndef _WIN32
typedef struct { int fd; const char* const* parts; int n; int delay_ms; int close_after; } Writer;
static void writer_thread(void* p) {
    Writer* w = (Writer*)p;
    for (int i = 0; i < w->n; ++i) {
        const char* s = w->parts[i]; size_t len = strlen(s), off = 0;
        while (off < len) { ssize_t k = write(w->fd, s + off, len - off); if (k <= 0) { i = w->n - 1; break; } off += (size_t)k; }
        if (w->delay_ms) nz_thread_sleep(w->delay_ms);
    }
    if (w->close_after) close(w->fd);
}

static double now_s(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9; }

/* Sends `parts` from a second thread and returns what nz_http_recv gave back. `close_after` = peer closes
 * when done; otherwise the connection stays open and nz_http_recv must notice by itself that the message is complete. */
static char* recv_case(const char* const* parts, int n, int delay_ms, int close_after, int maxBytes, double* elapsed) {
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) { CHECK(0); return strdup(""); }
    Writer w = { sv[1], parts, n, delay_ms, close_after };
    void* t = nz_thread_new(writer_thread, &w);
    nz_thread_start(t);
    double t0 = now_s();
    char* got = nz_http_recv(sv[0], maxBytes);
    *elapsed = now_s() - t0;
    /* Close the read end BEFORE joining: recv may stop early (maxBytes) while the writer is still blocked on a
     * full socket buffer (8 KB on macOS). Closing makes its write() fail with EPIPE instead of hanging. */
    close(sv[0]);
    nz_thread_wait(t);
    if (!close_after) close(sv[1]);
    return got;
}

static void test_http_recv(void) {
    signal(SIGPIPE, SIG_IGN);       /* a write to a closed peer must return EPIPE, not kill the test */
    double el;
    char* got;

    { const char* parts[] = { "GET /index HTTP/1.1\r\nHost: loc", "alhost\r\nAccept: */*\r\n\r\n" };      /* complete GET, peer stays connected */
      got = recv_case(parts, 2, 30, 0, 65536, &el);
      CHECK(strcmp(got, "GET /index HTTP/1.1\r\nHost: localhost\r\nAccept: */*\r\n\r\n") == 0 && el < 5.0); free(got); }

    { const char* parts[] = { "POST /p HTTP/1.1\r\nContent-Length: 11\r\n\r\nhel", "lo ", "world" };         /* body in pieces */
      got = recv_case(parts, 3, 30, 0, 65536, &el);
      CHECK(strcmp(got, "POST /p HTTP/1.1\r\nContent-Length: 11\r\n\r\nhello world") == 0 && el < 5.0); free(got); }

    { const char* parts[] = { "POST /p HTTP/1.1\r\ncontent-length: 3\r\n\r\nabc" };                          /* header names are case-insensitive */
      got = recv_case(parts, 1, 0, 0, 65536, &el);
      CHECK(strstr(got, "abc") && el < 5.0); free(got); }

    { const char* parts[] = {                                                                                 /* hard chunked request */
          "POST /u HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\n\r\n",
          "9\r\nA\r\n0", "\r\n\r\nB\r\n3;x=y\r\nab", "c\r\n0\r\nX-T: 1\r\n", "\r\n" };
      got = recv_case(parts, 5, 30, 0, 65536, &el);
      const char* body = strstr(got, "\r\n\r\n");
      CHECK(body != NULL && el < 5.0);
      if (body) { char* d = nz_http_dechunk(body + 4); CHECK(strcmp(d, "A\r\n0\r\n\r\nBabc") == 0); free(d); }
      CHECK(strstr(got, "X-T: 1\r\n\r\n") != NULL);
      free(got); }

    { const char* parts[] = { "POST /u HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n0\r\n\r\n" };  /* all in one write */
      got = recv_case(parts, 1, 0, 0, 65536, &el);
      CHECK(strstr(got, "0\r\n\r\n") != NULL && el < 5.0); free(got); }

    { const char* parts[] = { "GET / HTTP/1.1\r\nHost: a" };                                                  /* truncated headers, peer closes */
      got = recv_case(parts, 1, 0, 1, 65536, &el);
      CHECK(strcmp(got, "GET / HTTP/1.1\r\nHost: a") == 0 && el < 5.0); free(got); }

    { const char* parts[] = { "POST / HTTP/1.1\r\nContent-Length: 100\r\n\r\n0123456789" };                 /* truncated body, peer closes */
      got = recv_case(parts, 1, 0, 1, 65536, &el);
      CHECK(strlen(got) == strlen("POST / HTTP/1.1\r\nContent-Length: 100\r\n\r\n0123456789") && el < 5.0); free(got); }

    { const char* parts[] = { "POST / HTTP/1.1\r\nContent-Length: 99999999999999999999999\r\n\r\nxy" };       /* absurd length: no overflow */
      got = recv_case(parts, 1, 0, 1, 65536, &el);
      CHECK(strstr(got, "xy") != NULL); free(got); }

    { const char* parts[] = { "POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\nZZ\r\n" };                 /* malformed chunk size: do not wait */
      got = recv_case(parts, 1, 0, 0, 65536, &el);
      CHECK(el < 5.0); free(got); }

    { char big[10001]; memset(big, 'a', sizeof big - 1); big[sizeof big - 1] = '\0';                          /* maxBytes caps the read */
      const char* parts[] = { big };
      got = recv_case(parts, 1, 0, 1, 100, &el);
      CHECK(strlen(got) == 100); free(got); }

    { char hdr[5000]; strcpy(hdr, "GET / HTTP/1.1\r\n");                                                      /* headers larger than 4096 bytes */
      while (strlen(hdr) < 4500) strcat(hdr, "X-Pad: 0123456789012345678901234567890123456789\r\n");
      strcat(hdr, "\r\n");
      const char* parts[] = { hdr };
      got = recv_case(parts, 1, 0, 0, 65536, &el);
      CHECK(strcmp(got, hdr) == 0 && el < 5.0); free(got); }

    { const char* parts[] = { "" };                                                                           /* nothing sent, peer closes */
      got = recv_case(parts, 1, 0, 1, 65536, &el);
      CHECK(strcmp(got, "") == 0); free(got); }

    CHECK_STR(nz_http_recv(-1, 100), "");                                                                     /* invalid arguments */
    CHECK_STR(nz_http_recv(0, 0), "");
}

/* ------------------------------------------------------------------ Process */
static NzStrArray* args_of(const char* a, const char* b, const char* c) {
    NzStrArray* v = nz_str_array_new();
    if (a) nz_str_array_push(v, a);
    if (b) nz_str_array_push(v, b);
    if (c) nz_str_array_push(v, c);
    return v;
}

typedef struct { char tag[16]; int ok; } ExecArg;
static void exec_worker(void* p) {
    ExecArg* e = (ExecArg*)p; e->ok = 1;
    for (int i = 0; i < 15; ++i) {
        NzStrArray* a = args_of(e->tag, NULL, NULL);
        int32_t code = nz_proc_exec("echo", a, NULL);
        char* out = nz_proc_last_stdout();
        char want[32]; snprintf(want, sizeof want, "%s\n", e->tag);
        if (code != 0 || strcmp(out, want) != 0) e->ok = 0;
        free(out);
        nz_release((NzObject*)a);
    }
}

static void test_process(void) {
    NzStrArray* a;
    char* s;

    a = args_of("hello", "world", NULL);
    CHECK(nz_proc_exec("echo", a, NULL) == 0);
    CHECK_STR(nz_proc_last_stdout(), "hello world\n");
    nz_release((NzObject*)a);

    a = args_of("-c", "echo out; echo err 1>&2; exit 3", NULL);
    CHECK(nz_proc_exec("sh", a, NULL) == 3);
    CHECK_STR(nz_proc_last_stdout(), "out\n");
    CHECK_STR(nz_proc_last_stderr(), "err\n");
    nz_release((NzObject*)a);

    CHECK(nz_proc_exec("nz-no-such-command-xyz", NULL, NULL) == 127);       /* exec failure is reported, not hidden */
    s = nz_proc_last_stdout(); CHECK(strcmp(s, "") == 0); free(s);

    a = args_of("-c", "pwd", NULL);                                          /* working directory */
    CHECK(nz_proc_exec("sh", a, "/") == 0);
    CHECK_STR(nz_proc_last_stdout(), "/\n");
    CHECK(nz_proc_exec("sh", a, "/nz-no-such-dir") == 127);
    nz_release((NzObject*)a);

    a = args_of("-c", "printf 'a b  c'; printf '\\n\\n'", NULL);             /* output is kept exactly */
    CHECK(nz_proc_exec("sh", a, NULL) == 0);
    CHECK_STR(nz_proc_last_stdout(), "a b  c\n\n");
    nz_release((NzObject*)a);

    /* spawn / is_running / wait: the exit code is not lost when is_running() collects the child first */
    a = args_of("-c", "exit 7", NULL);
    int32_t h = nz_proc_spawn("sh", a, NULL);
    CHECK(h >= 0);
    for (int i = 0; i < 500 && nz_proc_is_running(h); ++i) nz_thread_sleep(10);
    CHECK(!nz_proc_is_running(h));
    CHECK(nz_proc_wait(h) == 7);
    CHECK(nz_proc_wait(h) == -1);                                            /* the handle is gone */
    nz_release((NzObject*)a);

    a = args_of("30", NULL, NULL);                                           /* kill: child is reaped, handle freed */
    h = nz_proc_spawn("sleep", a, NULL);
    CHECK(h >= 0 && nz_proc_is_running(h));
    CHECK(nz_proc_kill(h));
    CHECK(!nz_proc_is_running(h) && nz_proc_wait(h) == -1);
    CHECK(!nz_proc_kill(h));
    nz_release((NzObject*)a);

    CHECK(nz_proc_spawn("", NULL, NULL) == -1 && nz_proc_spawn(NULL, NULL, NULL) == -1);
    CHECK(!nz_proc_kill(-1) && !nz_proc_kill(9999) && nz_proc_wait(-1) == -1 && !nz_proc_is_running(1000));

    for (int i = 0; i < 200; ++i) {                                          /* slots are recycled (table has 64) */
        int32_t x = nz_proc_spawn("true", NULL, NULL);
        if (x < 0 || nz_proc_wait(x) != 0) { CHECK(0); break; }
    }

    /* exec from several threads at once: private temp files, private "last output" */
    ExecArg ex[4]; void* args[4];
    for (int i = 0; i < 4; ++i) { snprintf(ex[i].tag, sizeof ex[i].tag, "t%d", i); ex[i].ok = 0; args[i] = &ex[i]; }
    run_threads(exec_worker, args, 4);
    for (int i = 0; i < 4; ++i) CHECK(ex[i].ok);

    CHECK(nz_proc_set_env("NZ_TEST_ENV", "value 1") && strcmp((s = nz_proc_get_env("NZ_TEST_ENV")), "value 1") == 0); free(s);
    CHECK(nz_proc_set_env("NZ_TEST_ENV", NULL)); CHECK_STR(nz_proc_get_env("NZ_TEST_ENV"), "");
    CHECK_STR(nz_proc_get_env(NULL), "");
    CHECK(nz_proc_current_pid() == (int32_t)getpid());
}
#endif

#ifndef _WIN32
/* Regression: recursive remove must delete a symlink, never the files of its target. */
static void write_file(const char* p) { FILE* f = fopen(p, "w"); if (f) { fputs("important", f); fclose(f); } }
static int there(const char* p) { struct stat st; return lstat(p, &st) == 0; }

static void test_remove_does_not_follow_symlinks(void) {
    char root[] = "/tmp/nz_rm_XXXXXX";
    CHECK(mkdtemp(root) != NULL);
    char victim[256], data[256], box[256], link[256], slash[300];
    snprintf(victim, sizeof victim, "%s/victim", root);
    snprintf(data, sizeof data, "%s/victim/data.txt", root);
    snprintf(box, sizeof box, "%s/box", root);
    snprintf(link, sizeof link, "%s/box/link", root);
    CHECK(mkdir(victim, 0755) == 0);
    write_file(data);

    /* link inside the removed directory */
    CHECK(mkdir(box, 0755) == 0);
    CHECK(symlink(victim, link) == 0);
    CHECK(nz_path_remove(box, 1));
    CHECK(!there(box));
    CHECK(there(data));

    /* the path itself is a link, also written "link/" and "link/." */
    const char* suffix[] = { "", "/", "/." };
    for (int i = 0; i < 3; ++i) {
        snprintf(link, sizeof link, "%s/top", root);
        snprintf(slash, sizeof slash, "%s%s", link, suffix[i]);
        CHECK(symlink(victim, link) == 0);
        CHECK(nz_path_remove(slash, 1));
        CHECK(!there(link));
        CHECK(there(data));
    }

    /* dangling link */
    CHECK(symlink("/nonexistent/nz", link) == 0);
    CHECK(nz_path_remove(link, 0));
    CHECK(!there(link));

    CHECK(nz_path_remove(root, 1));
}

#endif
/* RFC 4231 case 2 and the usual PBKDF2-HMAC-SHA256 vectors */
static void test_crypto(void) {
    CHECK(strcmp(nz_hmac_sha256_hex("4a656665", "what do ya want for nothing?"),
                 "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843") == 0);
    CHECK(strncmp(nz_pbkdf2_hex("password", "73616c74", 1),
                  "120fb6cffcf8b32c43e7225256c4f837a86548c92ccc35480805987cb70be17b", 64) == 0);
    CHECK(strncmp(nz_pbkdf2_hex("password", "73616c74", 4096),
                  "c5e478d59288c841aa530db6845c4c8d962893a001ce4e11a4963873aa98134a", 64) == 0);
    CHECK(strlen(nz_random_hex(16)) == 32);
    CHECK(strcmp(nz_random_hex(16), nz_random_hex(16)) != 0);
}

static void test_windows_quoting(void) {
    NzStrArray* a = nz_str_array_new();
    nz_str_array_push(a, "a\" & calc");
    nz_str_array_push(a, "dir\\");
    CHECK(strcmp(nz_win_cmdline("app", a), "\"app\" \"a\\\" & calc\" \"dir\\\\\"") == 0);
}

#ifndef _WIN32
/* A peer that drips bytes must be cut off by the total deadline. */
static void test_http_deadline(void) {
    int fd[2];
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, fd) == 0);
    pid_t pid = fork();
    if (pid == 0) {
        close(fd[0]);
        for (int i = 0; i < 40; ++i) { if (write(fd[1], "x", 1) != 1) break; usleep(100000); }
        _exit(0);
    }
    close(fd[1]);
    nz_http_recv_deadline_ms = 500;
    char* got = nz_http_recv(fd[0], 1000);
    CHECK(strlen(got) >= 1 && strlen(got) < 20);
    nz_http_recv_deadline_ms = 15000;
    close(fd[0]);
    kill(pid, SIGKILL);
    waitpid(pid, NULL, 0);
}
#endif

int main(void) {
    test_crypto();
    test_windows_quoting();
#ifndef _WIN32
    test_refcount_underflow();      /* forks: keep it before any thread exists */
#endif
    test_basics();
    test_refcount();
    test_thread_exceptions();
    test_rand();
    test_unicode();
    test_dechunk();
#ifndef _WIN32
    test_http_recv();
    test_process();
    test_http_deadline();
    test_remove_does_not_follow_symlinks();
#endif
    if (g_fail) { fprintf(stderr, "NZ runtime tests: %d of %d checks FAILED\n", g_fail, g_checks); return 1; }
    printf("NZ runtime tests passed (%d checks)\n", g_checks);
    return 0;
}
