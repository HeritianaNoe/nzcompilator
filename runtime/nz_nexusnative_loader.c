/* Loads the NexusNative shared runtime from the generated application's directory.
 * NZ source-level `extern` declarations resolve to its exported C ABI symbols.
 */
#if defined(_WIN32)
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#  include <stdio.h>
static HMODULE nz_nexusnative_module;
static void nz_load_nexusnative(void) {
    char path[MAX_PATH];
    DWORD n = GetModuleFileNameA(NULL, path, MAX_PATH);
    if (!n || n >= MAX_PATH) return;
    while (n && path[n - 1] != '\\' && path[n - 1] != '/') --n;
    if (n + sizeof("NexusNative.dll") >= MAX_PATH) return;
    snprintf(path + n, MAX_PATH - n, "%s", "NexusNative.dll");
    nz_nexusnative_module = LoadLibraryA(path);
}
#  if defined(__GNUC__) || defined(__clang__)   /* llvm-mingw, the toolchain nzc drives */
__attribute__((constructor)) static void nz_nexusnative_ctor(void) { nz_load_nexusnative(); }
#  else
#    pragma section(".CRT$XCU", read)
static void __cdecl nz_nexusnative_ctor(void) { nz_load_nexusnative(); }
__declspec(allocate(".CRT$XCU")) void (__cdecl *nz_nexusnative_ctor_ptr)(void) = nz_nexusnative_ctor;
#  endif
#elif defined(__APPLE__)
#  include <dlfcn.h>
#  include <mach-o/dyld.h>
#  include <limits.h>
#  include <stdio.h>
#  include <string.h>
static void *nz_nexusnative_module;
__attribute__((constructor)) static void nz_load_nexusnative(void) {
    char path[PATH_MAX]; uint32_t size = sizeof(path);
    if (_NSGetExecutablePath(path, &size) != 0) return;
    char *slash = strrchr(path, '/'); if (!slash) return;
    strcpy(slash + 1, "libNexusNative.dylib");
    nz_nexusnative_module = dlopen(path, RTLD_NOW | RTLD_LOCAL);
}
#else
#  include <dlfcn.h>
#  include <limits.h>
#  include <stdio.h>
#  include <string.h>
#  include <unistd.h>
static void *nz_nexusnative_module;
__attribute__((constructor)) static void nz_load_nexusnative(void) {
    char path[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", path, sizeof(path) - 1);
    if (n <= 0 || (size_t)n >= sizeof(path)) return;
    path[n] = '\0';
    char *slash = strrchr(path, '/'); if (!slash) return;
    strcpy(slash + 1, "libNexusNative.so");
    nz_nexusnative_module = dlopen(path, RTLD_NOW | RTLD_LOCAL);
}
#endif
