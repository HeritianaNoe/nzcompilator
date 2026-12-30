## Fixes (2026-12-30)

### 1. sealed_token test — Undefined identifier SecureToken
- Cause: lib/nz/security.nz had been emptied when moving crypto to nz.system.security.
- Fix: restored pure-NZ package nz.security with SecureToken, Hash, Aes, Cipher (tests + offline use).
- Production API remains: import nz.system.security; (libsodium).

### 2. examples/security — protected access on secretKey
- Cause: SignKeyPair.secretKey / publicKey fields were not public.
- Fix: fields marked public + getPublicKey()/getSecretKey() getters; example uses getters.

### Files changed
- lib/nz/security.nz (restored)
- lib/security.nz (shim)
- lib/nz/system/security.nz (public fields + getters)
- examples/security/main.nz (fixed)
