/*
 * minicrypto: a minimal stand-in for Apple's corecrypto kext, enough for the
 * open-source kernel to boot without it. See mc_provider.c.
 */
#ifndef _MINICRYPTO_H_
#define _MINICRYPTO_H_

#include <stdint.h>
#include <stdbool.h>
#include <corecrypto/ccdigest.h>

/* later corecrypto headers have these */
static inline uint32_t cc_load32_le(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static inline uint32_t cc_load32_be(const uint8_t *p) { return (uint32_t)p[3] | (uint32_t)p[2] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[0] << 24; }
static inline uint64_t cc_load64_be(const uint8_t *p) { return (uint64_t)cc_load32_be(p) << 32 | cc_load32_be(p + 4); }
static inline void cc_store32_le(uint32_t v, uint8_t *p) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static inline void cc_store32_be(uint32_t v, uint8_t *p) { p[3] = (uint8_t)v; p[2] = (uint8_t)(v >> 8); p[1] = (uint8_t)(v >> 16); p[0] = (uint8_t)(v >> 24); }
static inline void cc_store64_be(uint64_t v, uint8_t *p) { cc_store32_be((uint32_t)(v >> 32), p); cc_store32_be((uint32_t)v, p + 4); }

extern const struct ccdigest_info mc_md5_di;
extern const struct ccdigest_info mc_sha1_di;
extern const struct ccdigest_info mc_sha384_di;
extern const struct ccdigest_info mc_sha512_di;

void mc_digest(const struct ccdigest_info *di, size_t len, const void *data, void *digest);
const char *mc_digest_selftest(void);

/* AES (mc_aes.c) */
struct ccmode_ecb;
struct ccmode_cbc;
struct ccmode_ctr;
extern const struct ccmode_ecb mc_aes_ecb_encrypt, mc_aes_ecb_decrypt;
extern const struct ccmode_cbc mc_aes_cbc_encrypt, mc_aes_cbc_decrypt;
extern const struct ccmode_ctr mc_aes_ctr_crypt;
const char *mc_aes_selftest(void);

/* ChaCha20's block function (RFC 8439 2.3): blocks of 64 bytes from counter on, into out */
void mc_chacha20_blocks(const uint8_t key[32], uint32_t counter, const uint8_t nonce[12], uint8_t *out, size_t blocks);
const char *mc_chacha_selftest(void);

#endif /* _MINICRYPTO_H_ */
