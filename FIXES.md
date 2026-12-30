# Fixes — security link + tests (2026-12-30)

## Problem
`examples/security` failed to **link** on CI:
```
undefined reference to `nz_sec_available`
undefined reference to `nz_sec_init`
...
```
Unit tests were already 100% after restoring `SecureToken`.

## Cause
`import nz.system.security` declares `extern` symbols (`nz_sec_*`) that only exist in `libnzsecurity`.
CI builds examples without that native library → link failure.

## Fix
1. **runtime/nz_runtime.c** — weak stubs for every `nz_sec_*` symbol  
   - `nz_sec_available()` returns `0`  
   - other calls return `NULL` / `-1` / `0`  
   - when `libnzsecurity` is linked, its strong symbols override the stubs

2. **examples/security/main.nz** — demos pure `nz.security` (SecureToken) always, then optionally `nz.system.security` if available

3. (already fixed earlier)
   - `lib/nz/security.nz` restored (SecureToken, Hash, Aes, Cipher)
   - `lib/nz/system/security.nz` — public fields + getters on KeyPair / SignKeyPair

## Apply
Copy these files into the repo root (same relative paths), then rebuild.
