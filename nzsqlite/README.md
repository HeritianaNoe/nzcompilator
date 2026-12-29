# nzsqlite — SQLite backend for NZ

C ABI used by the standard package `nz.sqlite`.

- Backend: [SQLite](https://sqlite.org) amalgamation (public domain)
- Cross-platform: Windows, Linux, macOS

## Build

```bash
cmake -S nzsqlite -B build-nzsqlite -DCMAKE_BUILD_TYPE=Release
cmake --build build-nzsqlite -j
```

Produces `libnzsqlite.so` / `nzsqlite.dll` / `libnzsqlite.dylib`.

## Link from NZ

```bash
nzc run main.nz --link path/to/libnzsqlite.so
```

## Licence

SQLite — public domain. Wrapper — same as the NZ project.
