/* The protocol's crypto (crypto.h). Our own code from FIPS 180-4, RFC 2104 and RFC 8018.
 * MIT License. From InfinityPlus1 (https://gitlab.com/rolandhazoto/Plus1), Copyright (c) 2026 rolandhazoto. */
#include "crypto.h"

#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#else
#include <errno.h>
#include <unistd.h>
#if defined(__linux__) && !defined(__ANDROID__)   /* Android has getrandom only from 9 on: /dev/urandom there */
#include <sys/random.h>
#endif
#endif

/* ---- SHA-256 (FIPS 180-4) ---------------------------------------------------------------- */

static const uint32_t K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u };

#define ROR(x, n) ((x) >> (n) | (x) << (32 - (n)))

static void block(uint32_t h[8], const uint8_t *p) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 64; i++) {
        const uint32_t s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        const uint32_t s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], k = h[7];
    for (int i = 0; i < 64; i++) {
        const uint32_t t1 = k + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
        const uint32_t t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        k = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += k;
}

void po_sha256_init(po_sha256 *c) {
    static const uint32_t H0[8] = { 0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                                    0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u };
    memcpy(c->h, H0, sizeof H0);
    c->bytes = 0;
    c->n = 0;
}

void po_sha256_add(po_sha256 *c, const void *data, size_t n) {
    const uint8_t *p = (const uint8_t *)data;
    c->bytes += n;
    if (c->n) {
        const size_t take = 64 - c->n < n ? 64 - c->n : n;
        memcpy(c->buf + c->n, p, take);
        c->n += take; p += take; n -= take;
        if (c->n < 64) return;
        block(c->h, c->buf);
        c->n = 0;
    }
    for (; n >= 64; p += 64, n -= 64) block(c->h, p);
    if (n) { memcpy(c->buf, p, n); c->n = n; }
}

void po_sha256_done(po_sha256 *c, uint8_t out[32]) {
    const uint64_t bits = c->bytes * 8;
    uint8_t pad[72] = { 0x80 };
    const size_t padn = (c->n < 56 ? 56 : 120) - c->n;
    for (int i = 0; i < 8; i++) pad[padn + i] = (uint8_t)(bits >> (56 - 8 * i));
    const uint64_t keep = c->bytes;
    po_sha256_add(c, pad, padn + 8);
    c->bytes = keep;
    for (int i = 0; i < 8; i++) {
        out[4 * i] = (uint8_t)(c->h[i] >> 24); out[4 * i + 1] = (uint8_t)(c->h[i] >> 16);
        out[4 * i + 2] = (uint8_t)(c->h[i] >> 8); out[4 * i + 3] = (uint8_t)c->h[i];
    }
}

void po_sha256_once(const void *p, size_t n, uint8_t out[32]) {
    po_sha256 c;
    po_sha256_init(&c);
    po_sha256_add(&c, p, n);
    po_sha256_done(&c, out);
}

/* ---- HMAC (RFC 2104) and PBKDF2 (RFC 8018) ------------------------------------------------ */

typedef struct { po_sha256 in, out; } hmac_key;   /* the two pads, already hashed */

static void hmac_setup(hmac_key *k, const void *key, size_t klen) {
    uint8_t kb[64] = { 0 }, pad[64];
    if (klen > 64) po_sha256_once(key, klen, kb);
    else if (klen) memcpy(kb, key, klen);
    for (int i = 0; i < 64; i++) pad[i] = kb[i] ^ 0x36;
    po_sha256_init(&k->in);
    po_sha256_add(&k->in, pad, 64);
    for (int i = 0; i < 64; i++) pad[i] = kb[i] ^ 0x5c;
    po_sha256_init(&k->out);
    po_sha256_add(&k->out, pad, 64);
}

static void hmac_run(const hmac_key *k, const void *a, size_t an, const void *b, size_t bn, uint8_t out[32]) {
    po_sha256 c = k->in;
    uint8_t inner[32];
    po_sha256_add(&c, a, an);
    if (bn) po_sha256_add(&c, b, bn);
    po_sha256_done(&c, inner);
    c = k->out;
    po_sha256_add(&c, inner, 32);
    po_sha256_done(&c, out);
}

void po_hmac_sha256(const void *key, size_t klen, const void *msg, size_t n, uint8_t out[32]) {
    hmac_key k;
    hmac_setup(&k, key, klen);
    hmac_run(&k, msg, n, NULL, 0, out);
}

void po_pbkdf2_sha256(const void *pw, size_t pwlen, const void *salt, size_t slen, uint32_t iter, uint8_t *out, size_t outlen) {
    hmac_key k;
    hmac_setup(&k, pw, pwlen);
    for (uint32_t blk = 1; outlen; blk++) {
        const uint8_t be[4] = { (uint8_t)(blk >> 24), (uint8_t)(blk >> 16), (uint8_t)(blk >> 8), (uint8_t)blk };
        uint8_t u[32], t[32];
        hmac_run(&k, salt, slen, be, 4, u);
        memcpy(t, u, 32);
        for (uint32_t i = 1; i < iter; i++) {
            hmac_run(&k, u, 32, NULL, 0, u);
            for (int j = 0; j < 32; j++) t[j] ^= u[j];
        }
        const size_t take = outlen < 32 ? outlen : 32;
        memcpy(out, t, take);
        out += take;
        outlen -= take;
    }
}

int po_same(const void *a, const void *b, size_t n) {
    const uint8_t *x = (const uint8_t *)a, *y = (const uint8_t *)b;
    uint8_t d = 0;
    for (size_t i = 0; i < n; i++) d |= x[i] ^ y[i];
    return d == 0;
}

/* ---- Random bytes ------------------------------------------------------------------------- */

int po_random(void *out, size_t n) {
#ifdef _WIN32
    return BCryptGenRandom(NULL, (PUCHAR)out, (ULONG)n, BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0 ? 0 : -1;
#else
    uint8_t *p = (uint8_t *)out;
#if defined(__linux__) && !defined(__ANDROID__)   /* Android has getrandom only from 9 on: /dev/urandom there */
    while (n) {
        const ssize_t got = getrandom(p, n, 0);
        if (got < 0) { if (errno == EINTR) continue; break; }
        p += got;
        n -= (size_t)got;
    }
    if (!n) return 0;
#endif
    FILE *f = fopen("/dev/urandom", "rb");
    if (!f) return -1;
    const size_t got = fread(p, 1, n, f);
    fclose(f);
    return got == n ? 0 : -1;
#endif
}

/* ---- The account login --------------------------------------------------------------------- */

void po_login_keys(const char *password, const uint8_t salt[PO_SALT], uint32_t iter, uint8_t client_key[PO_KEY],
                   uint8_t stored_key[PO_KEY]) {
    uint8_t salted[32];
    po_pbkdf2_sha256(password, strlen(password), salt, PO_SALT, iter, salted, sizeof salted);
    po_hmac_sha256(salted, sizeof salted, "Client Key", 10, client_key);
    po_sha256_once(client_key, PO_KEY, stored_key);
    memset(salted, 0, sizeof salted);
}

static void signature(const uint8_t stored_key[PO_KEY], const char *account, const uint8_t sn[PO_NONCE],
                      const uint8_t cn[PO_NONCE], const uint8_t salt[PO_SALT], uint32_t iter, uint8_t out[32]) {
    uint8_t m[11 + 17 + PO_NONCE * 2 + PO_SALT + 4];
    size_t n = 0;
    memcpy(m, "P2IO login", 11);   /* its NUL too */
    n = 11;
    for (size_t i = 0; account[i] && i < 16; i++) m[n++] = (uint8_t)(account[i] >= 'A' && account[i] <= 'Z' ? account[i] + 32 : account[i]);
    m[n++] = 0;
    memcpy(m + n, sn, PO_NONCE); n += PO_NONCE;
    memcpy(m + n, cn, PO_NONCE); n += PO_NONCE;
    memcpy(m + n, salt, PO_SALT); n += PO_SALT;
    m[n++] = (uint8_t)iter; m[n++] = (uint8_t)(iter >> 8); m[n++] = (uint8_t)(iter >> 16); m[n++] = (uint8_t)(iter >> 24);
    po_hmac_sha256(stored_key, PO_KEY, m, n, out);
}

void po_login_proof(const uint8_t client_key[PO_KEY], const uint8_t stored_key[PO_KEY], const char *account,
                    const uint8_t server_nonce[PO_NONCE], const uint8_t client_nonce[PO_NONCE], const uint8_t salt[PO_SALT],
                    uint32_t iter, uint8_t proof[PO_KEY]) {
    uint8_t sig[32];
    signature(stored_key, account, server_nonce, client_nonce, salt, iter, sig);
    for (int i = 0; i < PO_KEY; i++) proof[i] = client_key[i] ^ sig[i];
}

int po_login_check(const uint8_t stored_key[PO_KEY], const char *account, const uint8_t server_nonce[PO_NONCE],
                   const uint8_t client_nonce[PO_NONCE], const uint8_t salt[PO_SALT], uint32_t iter,
                   const uint8_t proof[PO_KEY]) {
    uint8_t sig[32], ck[32], h[32];
    signature(stored_key, account, server_nonce, client_nonce, salt, iter, sig);
    for (int i = 0; i < PO_KEY; i++) ck[i] = proof[i] ^ sig[i];
    po_sha256_once(ck, sizeof ck, h);
    return po_same(h, stored_key, PO_KEY);
}

int po_account_name_ok(const char *name) {
    size_t n = 0;
    for (; name && name[n]; n++) {
        const char c = name[n];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) return 0;
    }
    return n >= 3 && n <= 16;
}

int po_password_ok(const char *password) {
    size_t n = 0;
    for (; password && password[n]; n++) if (password[n] < 0x20 || password[n] > 0x7E) return 0;
    return n >= 6 && n <= 63;
}
