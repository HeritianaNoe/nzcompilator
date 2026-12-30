# Fixes — class Hash collision + link stubs (2026-12-30)

## Error (this run)
```
lib/nz/system/security.nz:243:7: error[NZ0207]:
  class 'Hash' is already defined in lib/nz/security.nz
```
`examples/security` imports both packages → name clash.

## Fix
In **nz.system.security** only:
- `class Hash` renamed to **`class Blake2b`**
- API: `Blake2b.digest(msg)`, `Blake2b.blake2b(msg, keyHex?)`

`nz.security.Hash` (djb2 / checksum) is unchanged.

## Also in this zip (previous fixes)
| File | Change |
|------|--------|
| `runtime/nz_runtime.c` | Weak stubs for all `nz_sec_*` (link without libnzsecurity) |
| `lib/nz/security.nz` | SecureToken / Aes restored |
| `lib/nz/system/security.nz` | Blake2b + public KeyPair fields |
| `examples/security/main.nz` | Pure SecureToken + optional libsodium |

Unit tests were already 100%. Apply these paths into the repo root and rebuild.
