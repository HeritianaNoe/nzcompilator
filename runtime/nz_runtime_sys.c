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
 * Threads and locks (pthread / Win32)
 * ================================================================ */
/* Thread lifecycle states (Java-like) */
enum NzThreadState {
    NZ_THREAD_NEW = 0,
    NZ_THREAD_RUNNABLE = 1,
    NZ_THREAD_BLOCKED = 2,
    NZ_THREAD_WAITING = 3,
    NZ_THREAD_TERMINATED = 4
};

typedef struct {
    void (*entry)(void*);
    void* args;
    int started;
    int state;                /* NzThreadState */
#ifdef _WIN32
    HANDLE handle;
#else
    int finished;
    pthread_mutex_t mutex;
    pthread_cond_t done;
#endif
} NzThread;

/* Number of running threads: main() waits for all of them before exiting. */
#ifdef _WIN32
static volatile LONG nz_running = 0;
#else
static int nz_running = 0;
static pthread_mutex_t nz_running_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t nz_running_zero = PTHREAD_COND_INITIALIZER;
#endif

#ifdef _WIN32
static DWORD WINAPI nz_thread_main(LPVOID p) {
    NzThread* t = (NzThread*)p;
    t->state = NZ_THREAD_RUNNABLE;
    t->entry(t->args);
    t->state = NZ_THREAD_TERMINATED;
    InterlockedDecrement(&nz_running);
    return 0;
}
#else
static void* nz_thread_main(void* p) {
    NzThread* t = (NzThread*)p;
    t->state = NZ_THREAD_RUNNABLE;
    t->entry(t->args);
    pthread_mutex_lock(&t->mutex);
    t->finished = 1;
    t->state = NZ_THREAD_TERMINATED;
    pthread_cond_broadcast(&t->done);
    pthread_mutex_unlock(&t->mutex);
    pthread_mutex_lock(&nz_running_mutex);
    if (--nz_running == 0) pthread_cond_broadcast(&nz_running_zero);
    pthread_mutex_unlock(&nz_running_mutex);
    return NULL;
}
#endif

void* nz_thread_new(void (*entry)(void*), void* args) {
    NzThread* t = (NzThread*)calloc(1, sizeof(NzThread));
    if (!t) nz_throw("ThreadException: out of memory");
    t->entry = entry;
    t->args = args;
    t->state = NZ_THREAD_NEW;
#ifndef _WIN32
    pthread_mutex_init(&t->mutex, NULL);
    pthread_cond_init(&t->done, NULL);
#endif
    return t;
}

void nz_thread_start(void* p) {
    NzThread* t = (NzThread*)p;
    nz_check_object(t);
    if (t->started) nz_throw("ThreadException: thread already started");
    t->started = 1;
    t->state = NZ_THREAD_RUNNABLE;
#ifdef _WIN32
    InterlockedIncrement(&nz_running);
    t->handle = CreateThread(NULL, 0, nz_thread_main, t, 0, NULL);
    if (!t->handle) { InterlockedDecrement(&nz_running); nz_throw("ThreadException: cannot start thread"); }
#else
    pthread_mutex_lock(&nz_running_mutex);
    ++nz_running;
    pthread_mutex_unlock(&nz_running_mutex);
    pthread_t id;
    if (pthread_create(&id, NULL, nz_thread_main, t) != 0) {
        pthread_mutex_lock(&nz_running_mutex);
        --nz_running;
        pthread_mutex_unlock(&nz_running_mutex);
        nz_throw("ThreadException: cannot start thread");
    }
    pthread_detach(id);
#endif
}

void nz_thread_wait(void* p) {
    NzThread* t = (NzThread*)p;
    nz_check_object(t);
    if (!t->started) return;
#ifdef _WIN32
    WaitForSingleObject(t->handle, INFINITE);
#else
    pthread_mutex_lock(&t->mutex);
    while (!t->finished) pthread_cond_wait(&t->done, &t->mutex);
    pthread_mutex_unlock(&t->mutex);
#endif
}

bool nz_thread_is_alive(void* p) {
    NzThread* t = (NzThread*)p;
    nz_check_object(t);
    if (!t->started) return false;
#ifdef _WIN32
    return WaitForSingleObject(t->handle, 0) == WAIT_TIMEOUT;
#else
    pthread_mutex_lock(&t->mutex);
    bool alive = !t->finished;
    pthread_mutex_unlock(&t->mutex);
    return alive;
#endif
}

int32_t nz_thread_get_state(void* p) {
    NzThread* t = (NzThread*)p;
    nz_check_object(t);
    return (int32_t)t->state;
}

const char* nz_thread_state_name(int32_t state) {
    switch (state) {
        case NZ_THREAD_NEW: return "NEW";
        case NZ_THREAD_RUNNABLE: return "RUNNABLE";
        case NZ_THREAD_BLOCKED: return "BLOCKED";
        case NZ_THREAD_WAITING: return "WAITING";
        case NZ_THREAD_TERMINATED: return "TERMINATED";
        default: return "UNKNOWN";
    }
}

void nz_threads_wait_all(void) {
#ifdef _WIN32
    while (InterlockedCompareExchange(&nz_running, 0, 0) > 0) Sleep(1);
#else
    pthread_mutex_lock(&nz_running_mutex);
    while (nz_running > 0) pthread_cond_wait(&nz_running_zero, &nz_running_mutex);
    pthread_mutex_unlock(&nz_running_mutex);
#endif
}

/* Exit the process with the given status code (0 = success). */
void nz_exit(int32_t code) {
    exit((int)code);
}

/* Build a string[] from C main's argc/argv (see nz_set_args / nz_args below). */
NzStrArray* nz_args_from_argv(int argc, char** argv) {
    NzStrArray* a = nz_str_array_new();
    if (!a) return NULL;
    for (int i = 0; i < argc; ++i) {
        nz_str_array_push(a, argv[i] ? argv[i] : "");
    }
    return a;
}

/* Command line of the program (System.args() in nz.system): the first element is the program name. */
static int    nz_saved_argc = 0;
static char** nz_saved_argv = NULL;

void nz_set_args(int argc, char** argv) {
    nz_saved_argc = argc;
    nz_saved_argv = argv;
}

NzStrArray* nz_args(void) {
    return nz_args_from_argv(nz_saved_argc, nz_saved_argv);
}

/* ---- Future<T>: a thread that returns a value (nz.system) ----
   The result travels as a 64-bit slot (int, bool, double bits or a pointer). */
typedef struct {
    void* thread;
    int64_t value;
} NzFuture;

void* nz_future_new(void) {
    NzFuture* f = (NzFuture*)calloc(1, sizeof(NzFuture));
    if (!f) nz_throw("ThreadException: out of memory");
    return f;
}

/* Called before the task starts: creates the thread and starts it immediately. */
void nz_future_run(void* p, void (*entry)(void*), void* args) {
    NzFuture* f = (NzFuture*)p;
    nz_check_object(f);
    f->thread = nz_thread_new(entry, args);
    nz_thread_start(f->thread);
}

/* Called by the task itself when the function returns. */
void nz_future_set(void* p, int64_t v) {
    NzFuture* f = (NzFuture*)p;
    f->value = v;
}

/* Waits for the task to finish and returns its result (may be called several times). */
int64_t nz_future_get(void* p) {
    NzFuture* f = (NzFuture*)p;
    nz_check_object(f);
    nz_thread_wait(f->thread);
    return f->value;
}

bool nz_future_is_done(void* p) {
    NzFuture* f = (NzFuture*)p;
    nz_check_object(f);
    return !nz_thread_is_alive(f->thread);
}

void nz_thread_sleep(int32_t ms) {
    if (ms < 0) nz_throw("ThreadException: negative sleep time");
#ifdef _WIN32
    Sleep((DWORD)ms);
#else
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {}
#endif
}

/* Re-entrant lock, like Java's ReentrantLock: only the owner may unlock. */
#ifdef _WIN32
typedef struct { CRITICAL_SECTION cs; DWORD owner; int depth; } NzLock;
#else
typedef struct { pthread_mutex_t mutex; } NzLock;
#endif

void* nz_lock_new(void) {
    NzLock* l = (NzLock*)calloc(1, sizeof(NzLock));
    if (!l) nz_throw("LockException: out of memory");
#ifdef _WIN32
    InitializeCriticalSection(&l->cs);
#else
    pthread_mutexattr_t attr;
    pthread_mutexattr_init(&attr);
    pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&l->mutex, &attr);
    pthread_mutexattr_destroy(&attr);
#endif
    return l;
}

void nz_lock_lock(void* p) {
    NzLock* l = (NzLock*)p;
    nz_check_object(l);
#ifdef _WIN32
    EnterCriticalSection(&l->cs);
    l->owner = GetCurrentThreadId();
    l->depth++;
#else
    pthread_mutex_lock(&l->mutex);
#endif
}

void nz_lock_unlock(void* p) {
    NzLock* l = (NzLock*)p;
    nz_check_object(l);
#ifdef _WIN32
    if (l->owner != GetCurrentThreadId()) nz_throw("LockException: lock not held by this thread");
    if (--l->depth == 0) l->owner = 0;
    LeaveCriticalSection(&l->cs);
#else
    if (pthread_mutex_unlock(&l->mutex) != 0) nz_throw("LockException: lock not held by this thread");
#endif
}

/* Local date and time: [year, month, day, hour, minute, second] */
NzIntArray* nz_now(void) {
    time_t now = time(NULL);
    struct tm tmv;
#ifdef _WIN32
    localtime_s(&tmv, &now);
#else
    localtime_r(&now, &tmv);
#endif
    NzIntArray* a = nz_int_array_new();
    int32_t parts[6] = { tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday, tmv.tm_hour, tmv.tm_min, tmv.tm_sec };
    for (int i = 0; i < 6; ++i) nz_int_array_push(a, parts[i]);
    return a;
}

int32_t nz_char_code(const char* s, int32_t index) {
    if (!s || index < 0) return 0;
    size_t n = strlen(s);
    if ((size_t)index >= n) return 0;
    return (int32_t)(unsigned char)s[index];
}

char* nz_from_char_code(int32_t code) {
    if (code < 0) code = 0;
    if (code > 255) code = 255;
    char* s = (char*)malloc(2);
    if (!s) return NULL;
    s[0] = (char)(unsigned char)code;
    s[1] = '\0';
    return s;
}

/* ================================================================
/* ================================================================
 /* ================================================================
 * Process API
 * ================================================================ */
#define NZ_MAX_PROCS 64
typedef struct {
    int used;
#ifdef _WIN32
    PROCESS_INFORMATION pi;
#else
    pid_t pid;
#endif
} NzProcSlot;

static NzProcSlot g_procs[NZ_MAX_PROCS];
static char* g_last_stdout = NULL;
static char* g_last_stderr = NULL;

static int nz_proc_alloc(void) {
    for (int i = 0; i < NZ_MAX_PROCS; ++i) {
        if (!g_procs[i].used) {
            g_procs[i].used = 1;
            return i;
        }
    }
    return -1;
}

static void nz_proc_free_slot(int id) {
    if (id < 0 || id >= NZ_MAX_PROCS) return;
    g_procs[id].used = 0;
}

int32_t nz_proc_spawn(const char* cmd, NzStrArray* args, const char* workDir) {
    if (!cmd || !*cmd) return -1;
    int id = nz_proc_alloc();
    if (id < 0) return -1;

#ifdef _WIN32
    /* build command line */
    size_t total = strlen(cmd) + 3;
    if (args) {
        for (int32_t i = 0; i < args->length; ++i) {
            const char* a = args->data[i];
            total += (a ? strlen(a) : 0) + 3;
        }
    }
    char* cmdline = (char*)malloc(total + 8);
    if (!cmdline) { nz_proc_free_slot(id); return -1; }
    char* p = cmdline;
    *p++ = '"';
    strcpy(p, cmd); p += strlen(cmd);
    *p++ = '"';
    if (args) {
        for (int32_t i = 0; i < args->length; ++i) {
            *p++ = ' ';
            *p++ = '"';
            if (args->data[i]) { strcpy(p, args->data[i]); p += strlen(args->data[i]); }
            *p++ = '"';
        }
    }
    *p = '\0';

    STARTUPINFOA si;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    ZeroMemory(&g_procs[id].pi, sizeof(PROCESS_INFORMATION));
    BOOL ok = CreateProcessA(NULL, cmdline, NULL, NULL, FALSE, 0, NULL,
                             (workDir && *workDir) ? workDir : NULL,
                             &si, &g_procs[id].pi);
    free(cmdline);
    if (!ok) { nz_proc_free_slot(id); return -1; }
    return id;
#else
    pid_t pid = fork();
    if (pid < 0) { nz_proc_free_slot(id); return -1; }
    if (pid == 0) {
        /* child */
        if (workDir && *workDir) chdir(workDir);
        int argc = 1 + (args ? args->length : 0);
        char** argv = (char**)calloc((size_t)argc + 1, sizeof(char*));
        argv[0] = (char*)cmd;
        if (args) {
            for (int32_t i = 0; i < args->length; ++i)
                argv[i+1] = (char*)(args->data[i] ? args->data[i] : "");
        }
        execvp(cmd, argv);
        _exit(127);
    }
    g_procs[id].pid = pid;
    return id;
#endif
}

bool nz_proc_is_running(int32_t handleId) {
    if (handleId < 0 || handleId >= NZ_MAX_PROCS || !g_procs[handleId].used) return false;
#ifdef _WIN32
    DWORD code = 0;
    if (!GetExitCodeProcess(g_procs[handleId].pi.hProcess, &code)) return false;
    return code == STILL_ACTIVE;
#else
    int status = 0;
    pid_t r = waitpid(g_procs[handleId].pid, &status, WNOHANG);
    if (r == 0) return true;
    return false;
#endif
}

int32_t nz_proc_wait(int32_t handleId) {
    if (handleId < 0 || handleId >= NZ_MAX_PROCS || !g_procs[handleId].used) return -1;
#ifdef _WIN32
    WaitForSingleObject(g_procs[handleId].pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(g_procs[handleId].pi.hProcess, &code);
    CloseHandle(g_procs[handleId].pi.hProcess);
    CloseHandle(g_procs[handleId].pi.hThread);
    nz_proc_free_slot(handleId);
    return (int32_t)code;
#else
    int status = 0;
    waitpid(g_procs[handleId].pid, &status, 0);
    nz_proc_free_slot(handleId);
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return -1;
#endif
}

bool nz_proc_kill(int32_t handleId) {
    if (handleId < 0 || handleId >= NZ_MAX_PROCS || !g_procs[handleId].used) return false;
#ifdef _WIN32
    BOOL ok = TerminateProcess(g_procs[handleId].pi.hProcess, 1);
    if (ok) {
        CloseHandle(g_procs[handleId].pi.hProcess);
        CloseHandle(g_procs[handleId].pi.hThread);
        nz_proc_free_slot(handleId);
    }
    return ok != 0;
#else
    if (kill(g_procs[handleId].pid, SIGTERM) != 0) return false;
    nz_proc_free_slot(handleId);
    return true;
#endif
}

/* Simple exec that captures stdout/stderr via temporary files (portable) */
int32_t nz_proc_exec(const char* cmd, NzStrArray* args, const char* workDir) {
    free(g_last_stdout); g_last_stdout = NULL;
    free(g_last_stderr); g_last_stderr = NULL;

    char outPath[256], errPath[256];
#ifdef _WIN32
    snprintf(outPath, sizeof(outPath), "%s\\nz_out_%lu.txt", getenv("TEMP") ? getenv("TEMP") : ".", (unsigned long)GetCurrentProcessId());
    snprintf(errPath, sizeof(errPath), "%s\\nz_err_%lu.txt", getenv("TEMP") ? getenv("TEMP") : ".", (unsigned long)GetCurrentProcessId());
#else
    snprintf(outPath, sizeof(outPath), "/tmp/nz_out_%d.txt", getpid());
    snprintf(errPath, sizeof(errPath), "/tmp/nz_err_%d.txt", getpid());
#endif

#ifdef _WIN32
    size_t total = strlen(cmd) + 3;
    if (args) for (int32_t i = 0; i < args->length; ++i) total += (args->data[i] ? strlen(args->data[i]) : 0) + 3;
    char* cmdline = (char*)malloc(total + 8);
    if (!cmdline) return -1;
    char* p = cmdline;
    *p++ = '"'; strcpy(p, cmd); p += strlen(cmd); *p++ = '"';
    if (args) {
        for (int32_t i = 0; i < args->length; ++i) {
            *p++ = ' '; *p++ = '"';
            if (args->data[i]) { strcpy(p, args->data[i]); p += strlen(args->data[i]); }
            *p++ = '"';
        }
    }
    *p = '\0';

    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    HANDLE hOut = CreateFileA(outPath, GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    HANDLE hErr = CreateFileA(errPath, GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    STARTUPINFOA si; ZeroMemory(&si, sizeof(si)); si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = hOut; si.hStdError = hErr; si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION pi; ZeroMemory(&pi, sizeof(pi));
    BOOL ok = CreateProcessA(NULL, cmdline, NULL, NULL, TRUE, 0, NULL,
                             (workDir && *workDir) ? workDir : NULL, &si, &pi);
    free(cmdline);
    if (!ok) {
        if (hOut != INVALID_HANDLE_VALUE) CloseHandle(hOut);
        if (hErr != INVALID_HANDLE_VALUE) CloseHandle(hErr);
        return -1;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
    if (hOut != INVALID_HANDLE_VALUE) CloseHandle(hOut);
    if (hErr != INVALID_HANDLE_VALUE) CloseHandle(hErr);
#else
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        if (workDir && *workDir) chdir(workDir);
        int fdout = open(outPath, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        int fderr = open(errPath, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fdout >= 0) { dup2(fdout, STDOUT_FILENO); close(fdout); }
        if (fderr >= 0) { dup2(fderr, STDERR_FILENO); close(fderr); }
        int argc = 1 + (args ? args->length : 0);
        char** argv = (char**)calloc((size_t)argc + 1, sizeof(char*));
        argv[0] = (char*)cmd;
        if (args) for (int32_t i = 0; i < args->length; ++i)
            argv[i+1] = (char*)(args->data[i] ? args->data[i] : "");
        execvp(cmd, argv);
        _exit(127);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif

    g_last_stdout = nz_file_read(outPath);
    g_last_stderr = nz_file_read(errPath);
    nz_remove_file(outPath);
    nz_remove_file(errPath);
    return (int32_t)code;
}

char* nz_proc_last_stdout(void) {
    return g_last_stdout ? nz_str_dup(g_last_stdout) : nz_str_dup("");
}

char* nz_proc_last_stderr(void) {
    return g_last_stderr ? nz_str_dup(g_last_stderr) : nz_str_dup("");
}

char* nz_proc_get_env(const char* key) {
    if (!key) return nz_str_dup("");
    const char* v = getenv(key);
    return nz_str_dup(v ? v : "");
}

bool nz_proc_set_env(const char* key, const char* value) {
    if (!key) return false;
#ifdef _WIN32
    return _putenv_s(key, value ? value : "") == 0;
#else
    if (!value) return unsetenv(key) == 0;
    return setenv(key, value, 1) == 0;
#endif
}

int32_t nz_proc_current_pid(void) {
#ifdef _WIN32
    return (int32_t)GetCurrentProcessId();
#else
    return (int32_t)getpid();
#endif
}

/* ================================================================
 /* ================================================================
 * HTTP socket transport (blocking, simple)
 * ================================================================ */
static int g_wsa_inited = 0;

static void nz_http_ensure_wsa(void) {
#ifdef _WIN32
    if (!g_wsa_inited) {
        WSADATA wsa;
        WSAStartup(MAKEWORD(2, 2), &wsa);
        g_wsa_inited = 1;
    }
#endif
}

int32_t nz_http_listen(const char* host, int32_t port) {
    nz_http_ensure_wsa();
    if (port <= 0 || port > 65535) return -1;

#ifdef _WIN32
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return -1;
    int yes = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char*)&yes, sizeof(yes));
#else
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return -1;
    int yes = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
#endif

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    if (!host || !*host || strcmp(host, "0.0.0.0") == 0) {
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
    } else if (strcmp(host, "127.0.0.1") == 0 || strcmp(host, "localhost") == 0) {
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    } else {
        if (inet_pton(AF_INET, host, &addr.sin_addr) != 1) {
#ifdef _WIN32
            closesocket(s);
#else
            close(s);
#endif
            return -1;
        }
    }

    if (bind(s, (struct sockaddr*)&addr, sizeof(addr)) != 0) {
#ifdef _WIN32
        closesocket(s);
#else
        close(s);
#endif
        return -1;
    }
    if (listen(s, 16) != 0) {
#ifdef _WIN32
        closesocket(s);
#else
        close(s);
#endif
        return -1;
    }
    return (int32_t)s;
}

int32_t nz_http_accept(int32_t listenFd) {
    if (listenFd < 0) return -1;
    struct sockaddr_in client;
    socklen_t len = sizeof(client);
#ifdef _WIN32
    SOCKET c = accept((SOCKET)listenFd, (struct sockaddr*)&client, &len);
    if (c == INVALID_SOCKET) return -1;
    return (int32_t)c;
#else
    int c = accept(listenFd, (struct sockaddr*)&client, &len);
    return c;
#endif
}

char* nz_http_peer_addr(int32_t connFd) {
    if (connFd < 0) return nz_str_dup("");
    struct sockaddr_in addr;
    socklen_t len = sizeof(addr);
    if (getpeername(connFd, (struct sockaddr*)&addr, &len) != 0)
        return nz_str_dup("");
    char buf[64];
    const char* p = inet_ntop(AF_INET, &addr.sin_addr, buf, sizeof(buf));
    return nz_str_dup(p ? p : "");
}

char* nz_http_recv(int32_t connFd, int32_t maxBytes) {
    if (connFd < 0 || maxBytes <= 0) return nz_str_dup("");
    if (maxBytes > 4 * 1024 * 1024) maxBytes = 4 * 1024 * 1024;
    char* buf = (char*)malloc((size_t)maxBytes + 1);
    if (!buf) return nz_str_dup("");
    size_t total = 0;
    while (total < (size_t)maxBytes) {
#ifdef _WIN32
        int n = recv(connFd, buf + total, (int)(maxBytes - total), 0);
#else
        ssize_t n = recv(connFd, buf + total, maxBytes - total, 0);
#endif
        if (n <= 0) break;
        total += (size_t)n;
        /* stop early if we already have headers + body start and Content-Length satisfied is complex;
           for simplicity stop after one large read or when peer closes */
        if (total >= 4096 && strstr(buf, "\r\n\r\n")) break;
    }
    buf[total] = '\0';
    return buf;
}

void nz_http_send(int32_t connFd, const char* data) {
    if (connFd < 0 || !data) return;
    size_t len = strlen(data);
    size_t sent = 0;
    while (sent < len) {
#ifdef _WIN32
        int n = send(connFd, data + sent, (int)(len - sent), 0);
#else
        ssize_t n = send(connFd, data + sent, len - sent, 0);
#endif
        if (n <= 0) break;
        sent += (size_t)n;
    }
}

void nz_http_close(int32_t fd) {
    if (fd < 0) return;
#ifdef _WIN32
    closesocket((SOCKET)fd);
#else
    close(fd);
#endif
}

/* ----------------------------------------------------------------
 * HTTP client transport (outbound connect, read-until-close, dechunk)
 * ---------------------------------------------------------------- */

/* Connect to host:port (IPv4/IPv6, DNS resolved). Returns a socket fd or -1.
 * timeoutMs bounds connect(); it is also applied as send/recv timeout. */
int32_t nz_http_connect(const char* host, int32_t port, int32_t timeoutMs) {
    nz_http_ensure_wsa();
    if (!host || !*host || port <= 0 || port > 65535) return -1;
    if (timeoutMs <= 0) timeoutMs = 30000;

#ifndef _WIN32
    /* A write to a peer that already closed must fail with EPIPE, not kill us. */
    signal(SIGPIPE, SIG_IGN);
#endif

    char portStr[16];
    snprintf(portStr, sizeof(portStr), "%d", (int)port);

    struct addrinfo hints, *res = NULL, *rp;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, portStr, &hints, &res) != 0 || !res) return -1;

    int32_t result = -1;
    for (rp = res; rp != NULL; rp = rp->ai_next) {
#ifdef _WIN32
        SOCKET s = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
        if (s == INVALID_SOCKET) continue;
        u_long nb = 1;
        ioctlsocket(s, FIONBIO, &nb);
        int rc = connect(s, rp->ai_addr, (int)rp->ai_addrlen);
        int inProgress = (rc != 0 && WSAGetLastError() == WSAEWOULDBLOCK);
#else
        int s = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
        if (s < 0) continue;
        int flags = fcntl(s, F_GETFL, 0);
        fcntl(s, F_SETFL, flags | O_NONBLOCK);
        int rc = connect(s, rp->ai_addr, rp->ai_addrlen);
        int inProgress = (rc != 0 && errno == EINPROGRESS);
#endif
        int connected = (rc == 0);
        if (!connected && inProgress) {
            fd_set wfds;
            FD_ZERO(&wfds);
            FD_SET(s, &wfds);
            struct timeval tv;
            tv.tv_sec = timeoutMs / 1000;
            tv.tv_usec = (timeoutMs % 1000) * 1000;
            int sel = select((int)s + 1, NULL, &wfds, NULL, &tv);
            if (sel > 0) {
                int soErr = 0;
                socklen_t soLen = sizeof(soErr);
#ifdef _WIN32
                getsockopt(s, SOL_SOCKET, SO_ERROR, (char*)&soErr, &soLen);
#else
                getsockopt(s, SOL_SOCKET, SO_ERROR, &soErr, &soLen);
#endif
                connected = (soErr == 0);
            }
        }
        if (!connected) {
#ifdef _WIN32
            closesocket(s);
#else
            close(s);
#endif
            continue;
        }

        /* back to blocking mode with I/O timeouts */
#ifdef _WIN32
        nb = 0;
        ioctlsocket(s, FIONBIO, &nb);
        DWORD tmo = (DWORD)timeoutMs;
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tmo, sizeof(tmo));
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char*)&tmo, sizeof(tmo));
#else
        fcntl(s, F_SETFL, flags);
        struct timeval io;
        io.tv_sec = timeoutMs / 1000;
        io.tv_usec = (timeoutMs % 1000) * 1000;
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &io, sizeof(io));
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &io, sizeof(io));
#endif
        result = (int32_t)s;
        break;
    }
    freeaddrinfo(res);
    return result;
}

/* Read until the peer closes the connection (or maxBytes / timeout). */
char* nz_http_recv_all(int32_t connFd, int32_t maxBytes) {
    if (connFd < 0 || maxBytes <= 0) return nz_str_dup("");
    if (maxBytes > 64 * 1024 * 1024) maxBytes = 64 * 1024 * 1024;
    size_t cap = 8192, total = 0;
    char* buf = (char*)malloc(cap + 1);
    if (!buf) return nz_str_dup("");
    while (total < (size_t)maxBytes) {
        if (total == cap) {
            size_t ncap = cap * 2;
            if (ncap > (size_t)maxBytes) ncap = (size_t)maxBytes;
            char* nb = (char*)realloc(buf, ncap + 1);
            if (!nb) break;
            buf = nb;
            cap = ncap;
        }
#ifdef _WIN32
        int n = recv(connFd, buf + total, (int)(cap - total), 0);
#else
        ssize_t n = recv(connFd, buf + total, cap - total, 0);
#endif
        if (n <= 0) break;
        total += (size_t)n;
    }
    buf[total] = '\0';
    return buf;
}

/* Decode an HTTP/1.1 "Transfer-Encoding: chunked" body. */
char* nz_http_dechunk(const char* body) {
    if (!body) return nz_str_dup("");
    char* out = (char*)malloc(strlen(body) + 1);
    if (!out) return nz_str_dup("");
    size_t o = 0;
    const char* p = body;
    while (*p) {
        char* end = NULL;
        unsigned long sz = strtoul(p, &end, 16);
        if (end == p) break;                    /* not a chunk-size line */
        const char* eol = strstr(end, "\r\n");  /* skip chunk extensions */
        if (!eol) break;
        p = eol + 2;
        if (sz == 0) break;                     /* last chunk (trailers ignored) */
        size_t avail = strlen(p);
        size_t take = (size_t)sz < avail ? (size_t)sz : avail;
        memcpy(out + o, p, take);
        o += take;
        p += take;
        if (take < (size_t)sz) break;           /* truncated body */
        if (p[0] == '\r' && p[1] == '\n') p += 2;
    }
    out[o] = '\0';
    return out;
}
