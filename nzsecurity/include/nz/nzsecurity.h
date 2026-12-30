#ifndef NZ_SECURITY_H
#define NZ_SECURITY_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifdef _WIN32
#  ifdef NZSECURITY_EXPORTS
#    define NZSEC_API __declspec(dllexport)
#  else
#    define NZSEC_API __declspec(dllimport)
#  endif
#else
#  define NZSEC_API __attribute__((visibility("default")))
#endif

/* 1 when the library was compiled with libsodium and is ready. */
NZSEC_API int     nz_sec_available(void);

/* sodium_init(); returns 0 on success. */
NZSEC_API int     nz_sec_init(void);

NZSEC_API const char* nz_sec_version(void);

/* Cryptographically secure random bytes as lowercase hex (caller frees). */
NZSEC_API char*   nz_sec_random_bytes_hex(int32_t n);

/* crypto_secretbox_easy / open_easy — all hex strings, message is UTF-8 text. */
NZSEC_API char*   nz_sec_secretbox_seal_hex(const char* message,
                                            const char* keyHex,
                                            const char* nonceHex);
NZSEC_API char*   nz_sec_secretbox_open_hex(const char* cipherHex,
                                            const char* keyHex,
                                            const char* nonceHex);

/* "pkHex:skHex" (32+32 bytes). */
NZSEC_API char*   nz_sec_box_keypair_hex(void);
NZSEC_API char*   nz_sec_box_seal_hex(const char* message,
                                      const char* recipientPkHex,
                                      const char* senderSkHex);
NZSEC_API char*   nz_sec_box_open_hex(const char* cipherHex,
                                      const char* senderPkHex,
                                      const char* recipientSkHex);

/* Ed25519 — "pkHex:skHex" (32+64). */
NZSEC_API char*   nz_sec_sign_keypair_hex(void);
NZSEC_API char*   nz_sec_sign_detached_hex(const char* message, const char* skHex);
NZSEC_API int     nz_sec_sign_verify_detached_hex(const char* sigHex,
                                                  const char* message,
                                                  const char* pkHex);

/* BLAKE2b-256; keyHex may be NULL or empty. */
NZSEC_API char*   nz_sec_generichash_hex(const char* message, const char* keyHex);

/* Argon2id encoded string (crypto_pwhash_STRBYTES). */
NZSEC_API char*   nz_sec_pwhash_str(const char* password);
NZSEC_API int     nz_sec_pwhash_verify(const char* hash, const char* password);

/* Hex codec used by the NZ side when it needs raw int[]. */
NZSEC_API char*   nz_sec_hex_encode(const int64_t* bytes, int64_t length);
NZSEC_API int64_t* nz_sec_hex_decode(const char* hex, int64_t* out_len);

#ifdef __cplusplus
}
#endif

#endif /* NZ_SECURITY_H */
