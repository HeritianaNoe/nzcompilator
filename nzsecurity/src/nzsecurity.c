/**
 * nzsecurity — thin C ABI over libsodium for the NZ language.
 *
 * Build against a system or vendored libsodium (see CMakeLists.txt).
 * All exported functions that return char* allocate with malloc;
 * the NZ runtime / GC is responsible for eventual free.
 */
#include "nz/nzsecurity.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdint.h>

/* Prefer a real libsodium. When the header is missing the library still
 * builds but every call returns failure / NULL so NZ can detect it. */
#if defined(NZSEC_HAVE_SODIUM) || defined(HAVE_SODIUM)
#  include <sodium.h>
#  define HAS_SODIUM 1
#else
#  define HAS_SODIUM 0
#endif

/* ---- minimal helpers -------------------------------------------------- */

static char* nz_strdup(const char* s) {
    if (!s) return NULL;
    size_t n = strlen(s) + 1;
    char* p = (char*)malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

static char* hex_of(const unsigned char* bin, size_t len) {
    static const char* dig = "0123456789abcdef";
    char* out = (char*)malloc(len * 2 + 1);
    if (!out) return NULL;
    for (size_t i = 0; i < len; ++i) {
        out[i * 2]     = dig[bin[i] >> 4];
        out[i * 2 + 1] = dig[bin[i] & 0xf];
    }
    out[len * 2] = '\0';
    return out;
}

static int unhex(const char* hex, unsigned char* out, size_t expect) {
    if (!hex) return -1;
    size_t n = strlen(hex);
    if (n != expect * 2) return -1;
    for (size_t i = 0; i < expect; ++i) {
        int hi, lo;
        char c = hex[i * 2];
        if (c >= '0' && c <= '9') hi = c - '0';
        else if (c >= 'a' && c <= 'f') hi = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') hi = c - 'A' + 10;
        else return -1;
        c = hex[i * 2 + 1];
        if (c >= '0' && c <= '9') lo = c - '0';
        else if (c >= 'a' && c <= 'f') lo = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') lo = c - 'A' + 10;
        else return -1;
        out[i] = (unsigned char)((hi << 4) | lo);
    }
    return 0;
}

/* ---- exported API ----------------------------------------------------- */

NZSEC_API int nz_sec_available(void) {
#if HAS_SODIUM
    return 1;
#else
    return 0;
#endif
}

NZSEC_API int nz_sec_init(void) {
#if HAS_SODIUM
    return sodium_init() < 0 ? -1 : 0;
#else
    return -1;
#endif
}

NZSEC_API const char* nz_sec_version(void) {
#if HAS_SODIUM
    return sodium_version_string();
#else
    return "unavailable";
#endif
}

NZSEC_API char* nz_sec_random_bytes_hex(int32_t n) {
#if HAS_SODIUM
    if (n < 0 || n > 65536) return NULL;
    unsigned char* buf = (unsigned char*)malloc((size_t)n);
    if (!buf) return NULL;
    randombytes_buf(buf, (size_t)n);
    char* hex = hex_of(buf, (size_t)n);
    free(buf);
    return hex;
#else
    (void)n;
    return NULL;
#endif
}

NZSEC_API char* nz_sec_secretbox_seal_hex(const char* message,
                                          const char* keyHex,
                                          const char* nonceHex) {
#if HAS_SODIUM
    if (!message) message = "";
    size_t mlen = strlen(message);
    unsigned char key[crypto_secretbox_KEYBYTES];
    unsigned char nonce[crypto_secretbox_NONCEBYTES];
    if (unhex(keyHex, key, crypto_secretbox_KEYBYTES) != 0) return NULL;
    if (unhex(nonceHex, nonce, crypto_secretbox_NONCEBYTES) != 0) return NULL;

    size_t clen = mlen + crypto_secretbox_MACBYTES;
    unsigned char* c = (unsigned char*)malloc(clen);
    if (!c) return NULL;
    if (crypto_secretbox_easy(c, (const unsigned char*)message, mlen, nonce, key) != 0) {
        free(c);
        return NULL;
    }
    char* hex = hex_of(c, clen);
    free(c);
    return hex;
#else
    (void)message; (void)keyHex; (void)nonceHex;
    return NULL;
#endif
}

NZSEC_API char* nz_sec_secretbox_open_hex(const char* cipherHex,
                                          const char* keyHex,
                                          const char* nonceHex) {
#if HAS_SODIUM
    if (!cipherHex) return NULL;
    size_t clen = strlen(cipherHex) / 2;
    if (clen < crypto_secretbox_MACBYTES) return NULL;
    unsigned char* c = (unsigned char*)malloc(clen);
    unsigned char key[crypto_secretbox_KEYBYTES];
    unsigned char nonce[crypto_secretbox_NONCEBYTES];
    if (!c) return NULL;
    if (unhex(cipherHex, c, clen) != 0 ||
        unhex(keyHex, key, crypto_secretbox_KEYBYTES) != 0 ||
        unhex(nonceHex, nonce, crypto_secretbox_NONCEBYTES) != 0) {
        free(c);
        return NULL;
    }
    size_t mlen = clen - crypto_secretbox_MACBYTES;
    unsigned char* m = (unsigned char*)malloc(mlen + 1);
    if (!m) { free(c); return NULL; }
    if (crypto_secretbox_open_easy(m, c, clen, nonce, key) != 0) {
        free(c); free(m);
        return NULL;
    }
    free(c);
    m[mlen] = '\0';
    return (char*)m;
#else
    (void)cipherHex; (void)keyHex; (void)nonceHex;
    return NULL;
#endif
}

NZSEC_API char* nz_sec_box_keypair_hex(void) {
#if HAS_SODIUM
    unsigned char pk[crypto_box_PUBLICKEYBYTES];
    unsigned char sk[crypto_box_SECRETKEYBYTES];
    if (crypto_box_keypair(pk, sk) != 0) return NULL;
    char* pkh = hex_of(pk, crypto_box_PUBLICKEYBYTES);
    char* skh = hex_of(sk, crypto_box_SECRETKEYBYTES);
    if (!pkh || !skh) { free(pkh); free(skh); return NULL; }
    size_t n = strlen(pkh) + 1 + strlen(skh) + 1;
    char* out = (char*)malloc(n);
    if (out) snprintf(out, n, "%s:%s", pkh, skh);
    free(pkh); free(skh);
    return out;
#else
    return NULL;
#endif
}

NZSEC_API char* nz_sec_box_seal_hex(const char* message,
                                    const char* recipientPkHex,
                                    const char* senderSkHex) {
#if HAS_SODIUM
    if (!message) message = "";
    size_t mlen = strlen(message);
    unsigned char pk[crypto_box_PUBLICKEYBYTES];
    unsigned char sk[crypto_box_SECRETKEYBYTES];
    unsigned char nonce[crypto_box_NONCEBYTES];
    if (unhex(recipientPkHex, pk, crypto_box_PUBLICKEYBYTES) != 0) return NULL;
    if (unhex(senderSkHex, sk, crypto_box_SECRETKEYBYTES) != 0) return NULL;
    randombytes_buf(nonce, sizeof nonce);

    size_t clen = mlen + crypto_box_MACBYTES;
    unsigned char* c = (unsigned char*)malloc(clen + crypto_box_NONCEBYTES);
    if (!c) return NULL;
    /* layout: nonce || ciphertext */
    memcpy(c, nonce, crypto_box_NONCEBYTES);
    if (crypto_box_easy(c + crypto_box_NONCEBYTES, (const unsigned char*)message,
                        mlen, nonce, pk, sk) != 0) {
        free(c);
        return NULL;
    }
    char* hex = hex_of(c, clen + crypto_box_NONCEBYTES);
    free(c);
    return hex;
#else
    (void)message; (void)recipientPkHex; (void)senderSkHex;
    return NULL;
#endif
}

NZSEC_API char* nz_sec_box_open_hex(const char* cipherHex,
                                    const char* senderPkHex,
                                    const char* recipientSkHex) {
#if HAS_SODIUM
    if (!cipherHex) return NULL;
    size_t total = strlen(cipherHex) / 2;
    if (total < crypto_box_NONCEBYTES + crypto_box_MACBYTES) return NULL;
    unsigned char* buf = (unsigned char*)malloc(total);
    unsigned char pk[crypto_box_PUBLICKEYBYTES];
    unsigned char sk[crypto_box_SECRETKEYBYTES];
    if (!buf) return NULL;
    if (unhex(cipherHex, buf, total) != 0 ||
        unhex(senderPkHex, pk, crypto_box_PUBLICKEYBYTES) != 0 ||
        unhex(recipientSkHex, sk, crypto_box_SECRETKEYBYTES) != 0) {
        free(buf);
        return NULL;
    }
    const unsigned char* nonce = buf;
    const unsigned char* c = buf + crypto_box_NONCEBYTES;
    size_t clen = total - crypto_box_NONCEBYTES;
    size_t mlen = clen - crypto_box_MACBYTES;
    unsigned char* m = (unsigned char*)malloc(mlen + 1);
    if (!m) { free(buf); return NULL; }
    if (crypto_box_open_easy(m, c, clen, nonce, pk, sk) != 0) {
        free(buf); free(m);
        return NULL;
    }
    free(buf);
    m[mlen] = '\0';
    return (char*)m;
#else
    (void)cipherHex; (void)senderPkHex; (void)recipientSkHex;
    return NULL;
#endif
}

NZSEC_API char* nz_sec_sign_keypair_hex(void) {
#if HAS_SODIUM
    unsigned char pk[crypto_sign_PUBLICKEYBYTES];
    unsigned char sk[crypto_sign_SECRETKEYBYTES];
    if (crypto_sign_keypair(pk, sk) != 0) return NULL;
    char* pkh = hex_of(pk, crypto_sign_PUBLICKEYBYTES);
    char* skh = hex_of(sk, crypto_sign_SECRETKEYBYTES);
    if (!pkh || !skh) { free(pkh); free(skh); return NULL; }
    size_t n = strlen(pkh) + 1 + strlen(skh) + 1;
    char* out = (char*)malloc(n);
    if (out) snprintf(out, n, "%s:%s", pkh, skh);
    free(pkh); free(skh);
    return out;
#else
    return NULL;
#endif
}

NZSEC_API char* nz_sec_sign_detached_hex(const char* message, const char* skHex) {
#if HAS_SODIUM
    if (!message) message = "";
    unsigned char sk[crypto_sign_SECRETKEYBYTES];
    if (unhex(skHex, sk, crypto_sign_SECRETKEYBYTES) != 0) return NULL;
    unsigned char sig[crypto_sign_BYTES];
    unsigned long long siglen = 0;
    if (crypto_sign_detached(sig, &siglen, (const unsigned char*)message,
                             strlen(message), sk) != 0) return NULL;
    return hex_of(sig, (size_t)siglen);
#else
    (void)message; (void)skHex;
    return NULL;
#endif
}

NZSEC_API int nz_sec_sign_verify_detached_hex(const char* sigHex,
                                              const char* message,
                                              const char* pkHex) {
#if HAS_SODIUM
    if (!message) message = "";
    unsigned char sig[crypto_sign_BYTES];
    unsigned char pk[crypto_sign_PUBLICKEYBYTES];
    if (unhex(sigHex, sig, crypto_sign_BYTES) != 0) return 0;
    if (unhex(pkHex, pk, crypto_sign_PUBLICKEYBYTES) != 0) return 0;
    return crypto_sign_verify_detached(sig, (const unsigned char*)message,
                                       strlen(message), pk) == 0 ? 1 : 0;
#else
    (void)sigHex; (void)message; (void)pkHex;
    return 0;
#endif
}

NZSEC_API char* nz_sec_generichash_hex(const char* message, const char* keyHex) {
#if HAS_SODIUM
    if (!message) message = "";
    unsigned char out[32];
    const unsigned char* key = NULL;
    size_t keylen = 0;
    unsigned char keybuf[64];
    if (keyHex && keyHex[0]) {
        size_t kn = strlen(keyHex) / 2;
        if (kn > sizeof keybuf) kn = sizeof keybuf;
        if (unhex(keyHex, keybuf, kn) != 0) return NULL;
        key = keybuf;
        keylen = kn;
    }
    if (crypto_generichash(out, sizeof out,
                           (const unsigned char*)message, strlen(message),
                           key, keylen) != 0) return NULL;
    return hex_of(out, sizeof out);
#else
    (void)message; (void)keyHex;
    return NULL;
#endif
}

NZSEC_API char* nz_sec_pwhash_str(const char* password) {
#if HAS_SODIUM
    if (!password) password = "";
    char* out = (char*)malloc(crypto_pwhash_STRBYTES);
    if (!out) return NULL;
    if (crypto_pwhash_str(out, password, strlen(password),
                          crypto_pwhash_OPSLIMIT_INTERACTIVE,
                          crypto_pwhash_MEMLIMIT_INTERACTIVE) != 0) {
        free(out);
        return NULL;
    }
    return out;
#else
    (void)password;
    return NULL;
#endif
}

NZSEC_API int nz_sec_pwhash_verify(const char* hash, const char* password) {
#if HAS_SODIUM
    if (!hash || !password) return 0;
    return crypto_pwhash_str_verify(hash, password, strlen(password)) == 0 ? 1 : 0;
#else
    (void)hash; (void)password;
    return 0;
#endif
}

/* Hex encode of an int64_t array whose values are 0..255 (NZ byte array). */
NZSEC_API char* nz_sec_hex_encode(const int64_t* bytes, int64_t length) {
    if (!bytes || length < 0) return nz_strdup("");
    unsigned char* tmp = (unsigned char*)malloc((size_t)length);
    if (!tmp) return NULL;
    for (int64_t i = 0; i < length; ++i) tmp[i] = (unsigned char)(bytes[i] & 0xff);
    char* hex = hex_of(tmp, (size_t)length);
    free(tmp);
    return hex;
}

NZSEC_API int64_t* nz_sec_hex_decode(const char* hex, int64_t* out_len) {
    if (out_len) *out_len = 0;
    if (!hex) return NULL;
    size_t n = strlen(hex);
    if (n % 2) return NULL;
    size_t len = n / 2;
    int64_t* arr = (int64_t*)malloc(sizeof(int64_t) * len);
    if (!arr) return NULL;
    for (size_t i = 0; i < len; ++i) {
        unsigned char b;
        if (unhex(hex + i * 2, &b, 1) != 0) { free(arr); return NULL; }
        arr[i] = b;
    }
    if (out_len) *out_len = (int64_t)len;
    return arr;
}
