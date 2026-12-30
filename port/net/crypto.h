/* The protocol's crypto: SHA-256, HMAC-SHA-256, PBKDF2-HMAC-SHA-256, random bytes, and the
 * account login built on them (docs/protocol.md 4.1, "Accounts").
 *
 * Our own code, written from the public standards (FIPS 180-4, RFC 2104, RFC 8018), checked
 * against their published test vectors in server/tests. Portable C99: Windows takes its random
 * bytes from BCryptGenRandom, everything else from getrandom()/getentropy()//dev/urandom.
 *
 * MIT License. From InfinityPlus1 (https://gitlab.com/rolandhazoto/Plus1), Copyright (c) 2026 rolandhazoto. */
#ifndef PSP2I_NET_CRYPTO_H
#define PSP2I_NET_CRYPTO_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t h[8];
    uint64_t bytes;
    uint8_t buf[64];
    size_t n;
} po_sha256;

void po_sha256_init(po_sha256 *c);
void po_sha256_add(po_sha256 *c, const void *p, size_t n);
void po_sha256_done(po_sha256 *c, uint8_t out[32]);
void po_sha256_once(const void *p, size_t n, uint8_t out[32]);

void po_hmac_sha256(const void *key, size_t klen, const void *msg, size_t n, uint8_t out[32]);
/* PBKDF2 with HMAC-SHA-256 (RFC 8018 5.2); any output length. */
void po_pbkdf2_sha256(const void *pw, size_t pwlen, const void *salt, size_t slen, uint32_t iter, uint8_t *out, size_t outlen);

/* Bytes from the system's secure random source: 0, or -1 when it failed (out is then unusable). */
int po_random(void *out, size_t n);

/* 1 when equal; takes the same time wherever they differ. */
int po_same(const void *a, const void *b, size_t n);

/* ---- The account login (a SCRAM-style challenge and response, docs/protocol.md 4.1) ----
 *
 *   salted = PBKDF2-HMAC-SHA-256(password, salt, iterations, 32 bytes)
 *   client key = HMAC(salted, "Client Key"), stored key = SHA-256(client key)
 *   the server keeps salt, iterations and the stored key; never the password or the client key
 *   login: proof = client key XOR HMAC(stored key, auth message); the server takes the client
 *   key back out with the same HMAC and checks SHA-256 of it against the stored key
 *   auth message = "P2IO login" 0, the account name (lower case) 0, server nonce (32), client
 *   nonce (32), salt (16), iterations (u32, little-endian) */
#define PO_SALT     16
#define PO_NONCE    32
#define PO_KEY      32
#define PO_ITER_MIN 10000u
#define PO_ITER_MAX 10000000u

void po_login_keys(const char *password, const uint8_t salt[PO_SALT], uint32_t iter, uint8_t client_key[PO_KEY],
                   uint8_t stored_key[PO_KEY]);
void po_login_proof(const uint8_t client_key[PO_KEY], const uint8_t stored_key[PO_KEY], const char *account,
                    const uint8_t server_nonce[PO_NONCE], const uint8_t client_nonce[PO_NONCE], const uint8_t salt[PO_SALT],
                    uint32_t iter, uint8_t proof[PO_KEY]);
/* 1 when the proof shows the client knows the password behind stored_key. */
int  po_login_check(const uint8_t stored_key[PO_KEY], const char *account, const uint8_t server_nonce[PO_NONCE],
                    const uint8_t client_nonce[PO_NONCE], const uint8_t salt[PO_SALT], uint32_t iter,
                    const uint8_t proof[PO_KEY]);

/* Account names: 3-16 of A-Z a-z 0-9 - _ (1 valid). Passwords: 6-63 printable ASCII (1 valid). */
int po_account_name_ok(const char *name);
int po_password_ok(const char *password);

#ifdef __cplusplus
}
#endif

#endif
