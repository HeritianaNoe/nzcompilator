# NZ language — security / stream / zip update

## A) `nz.system.security` (libsodium)

- **Removed** the pure-NZ educational implementation that lived in `lib/nz/security.nz`
  (AES-in-source, educational Cipher, deterministic tokens, …).
- **New canonical package**: `import nz.system.security;`
  - Backed by **libsodium** through the `nzsecurity` shared library.
  - Classes: `Security`, `Random`, `Hex`, `SecretBox`, `KeyPair` / `Box`,
    `SignKeyPair` / `Sign`, `Hash` (BLAKE2b), `Password` (Argon2id).
- Compatibility:
  - `lib/nz/security.nz` is now an empty shim with a comment pointing to the new package.
  - `lib/security.nz` re-exports `nz.system.security` for a smooth transition.
- Native: `nzsecurity/` (CMake + C ABI). Build with system libsodium
  (`pkg-config libsodium`) or `-DSODIUM_ROOT=...`.
- Example: `examples/security_demo.nz`

## B) `nz.io.zip` (miniz)

- New package: `import nz.io.zip;`
- Classes: `Zip`, `ZipWriter`, `ZipReader`.
- Backend: **miniz** (public domain) in `third_party/miniz/` + `nzzip/` native library.
- Example: `examples/zip_demo.nz`

## C) Stream packages

- `nz.audio` → **`nz.stream.audio`**
- `nz.video` → **`nz.stream.video`**
- Old packages remain as thin shims (`import nz.stream.audio;` / `video`) so existing
  code continues to compile while you migrate.
- Example: `examples/stream_audio_demo.nz`

## Build notes

```bash
# libsodium (required for real crypto)
# Debian/Ubuntu: apt install libsodium-dev
# or build from https://github.com/jedisct1/libsodium and pass -DSODIUM_ROOT=...

cmake -S nzsecurity -B build/nzsecurity
cmake --build build/nzsecurity

cmake -S nzzip -B build/nzzip
cmake --build build/nzzip
```

The NZ compiler / runtime loader should pick up `libnzsecurity.so` / `libnzzip.so`
the same way it already loads `libnzaudio` and `libnzvideo`.
