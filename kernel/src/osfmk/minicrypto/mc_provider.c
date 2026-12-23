/*
 * minicrypto for xnu-6153: what the closed corecrypto kext registers, from HakiOS's ciphers and digests (mc_aes.c,
 * mc_digests.c, and the refusals below) with a random generator of its own for this kernel's interface.
 */
#include <mach/mach_types.h>
#include <kern/debug.h>
#include <kern/simple_lock.h>
#include <machine/machine_routines.h>
#include <libkern/crypto/register_crypto.h>
#include <libkern/section_keywords.h>
#include <corecrypto/cc_priv.h>
#include <corecrypto/cc_error.h>
#include <corecrypto/ccdes.h>
#include <corecrypto/ccdigest.h>
#include <corecrypto/cchmac.h>
#include <corecrypto/cckprng.h>
#include <corecrypto/ccrng.h>
#include <corecrypto/ccsha2.h>
#include <corecrypto/ccmode.h>
#include <prng/random.h>
#include <string.h>
#include "minicrypto.h"

#ifndef CCMODE_NOT_SUPPORTED
#define CCMODE_NOT_SUPPORTED (-4)
#endif
#ifndef CCDES_BLOCK_SIZE
#define CCDES_BLOCK_SIZE 8
#endif
#ifndef CCCHACHA20POLY1305_TAG_NBYTES
#define CCCHACHA20POLY1305_TAG_NBYTES 16
#endif
extern int printf(const char *, ...);
extern void read_random(void *buffer, u_int numBytes);

/* The kernel's generator: key = HMAC-SHA256(key, everything fed in); output = HMAC(key, counter); then the key moves on. */
static struct {
	uint8_t key[32];
	uint64_t counter;
	const void *pool;
	size_t pool_size;
	uint8_t ctx[8];
} prng;
decl_simple_lock_data(static, prng_lock);

static void
prng_feed(size_t n, const void *data)
{
	cchmac(ccsha256_di(), sizeof(prng.key), prng.key, n, data, prng.key);
}
static void
prng_init(__unused struct cckprng_ctx *ctx, __unused unsigned gens, size_t pool_size, const void *pool,
    __unused const uint32_t *samples, size_t seed_size, const void *seed, size_t nonce_size, const void *nonce)
{
	simple_lock_init(&prng_lock, 0);
	prng.pool = pool;
	prng.pool_size = pool_size;
	prng_feed(seed_size, seed);
	prng_feed(nonce_size, nonce);
}
static void
prng_initgen(__unused struct cckprng_ctx *ctx, __unused unsigned gen)
{
}
static void
prng_reseed(__unused struct cckprng_ctx *ctx, size_t n, const void *seed)
{
	boolean_t on = ml_set_interrupts_enabled(FALSE);
	simple_lock(&prng_lock, LCK_GRP_NULL);
	prng_feed(n, seed);
	simple_unlock(&prng_lock);
	ml_set_interrupts_enabled(on);
}
static void
prng_refresh(struct cckprng_ctx *ctx)
{
	prng_reseed(ctx, prng.pool_size, prng.pool);
}
static void
prng_generate(__unused struct cckprng_ctx *ctx, __unused unsigned gen, size_t n, void *out)
{
	uint8_t block[32], *to = out;
	boolean_t on = ml_set_interrupts_enabled(FALSE);

	simple_lock(&prng_lock, LCK_GRP_NULL);
	if ((prng.counter & 0xff) == 0) {
		prng_feed(prng.pool_size, prng.pool);
	}
	while (n != 0) {
		size_t k = n < sizeof(block) ? n : sizeof(block);

		prng.counter++;
		cchmac(ccsha256_di(), sizeof(prng.key), prng.key, sizeof(prng.counter), &prng.counter, block);
		memcpy(to, block, k);
		to += k;
		n -= k;
	}
	prng.counter++;
	prng_feed(sizeof(prng.counter), &prng.counter);
	simple_unlock(&prng_lock);
	ml_set_interrupts_enabled(on);
	cc_clear(sizeof(block), block);
}
static const struct cckprng_funcs prng_funcs_ours = {
	.init = prng_init, .initgen = prng_initgen, .reseed = prng_reseed, .refresh = prng_refresh, .generate = prng_generate,
};
static int
rng_generate(__unused struct ccrng_state *rng, size_t n, void *out)
{
	read_random(out, (u_int)n);
	return 0;
}
static struct ccrng_state rng_state = { .generate = rng_generate };
static struct ccrng_state *
mc_ccrng(int *error)
{
	if (error != NULL) {
		*error = 0;
	}
	return &rng_state;
}

static void
mc_ccdigest_final(const struct ccdigest_info *di, ccdigest_ctx_t ctx, void *digest)
{
	di->final(di, ctx, digest);
}

static void
mc_ccdigest(const struct ccdigest_info *di, unsigned long len, const void *data, void *digest)
{
	mc_digest(di, len, data, digest);
}

/* 0 for an algorithm that is not here: a size query is how a caller finds out */
#define MC_REFUSED_CTX_SIZE 16

static int
mc_refused_ecb_init(const struct ccmode_ecb *ecb __unused, ccecb_ctx *ctx, size_t key_nbytes __unused,
    const void *key __unused)
{
	cc_clear(MC_REFUSED_CTX_SIZE, ctx);
	return CCMODE_NOT_SUPPORTED;
}

static int
mc_refused_ecb(const ccecb_ctx *ctx __unused, size_t nblocks, const void *in __unused, void *out)
{
	cc_clear(nblocks * CCDES_BLOCK_SIZE, out);
	return CCMODE_NOT_SUPPORTED;
}

static int
mc_refused_cbc_init(const struct ccmode_cbc *cbc __unused, cccbc_ctx *ctx, size_t key_len __unused,
    const void *key __unused)
{
	cc_clear(MC_REFUSED_CTX_SIZE, ctx);
	return CCMODE_NOT_SUPPORTED;
}

static int
mc_refused_cbc(const cccbc_ctx *ctx __unused, cccbc_iv *iv __unused, size_t nblocks, const void *in __unused, void *out)
{
	cc_clear(nblocks * CCDES_BLOCK_SIZE, out);
	return CCMODE_NOT_SUPPORTED;
}

static const struct ccmode_ecb mc_refused_des_ecb = {
	.size = MC_REFUSED_CTX_SIZE,
	.block_size = CCDES_BLOCK_SIZE,
	.init = mc_refused_ecb_init,
	.ecb = mc_refused_ecb,
};

static const struct ccmode_cbc mc_refused_des_cbc = {
	.size = MC_REFUSED_CTX_SIZE,
	.block_size = CCDES_BLOCK_SIZE,
	.init = mc_refused_cbc_init,
	.cbc = mc_refused_cbc,
};

static int
mc_refused_des_key_is_weak(void *key __unused, unsigned long length __unused)
{
	return 1;
}

static void
mc_refused_des_key_set_odd_parity(void *key __unused, unsigned long length __unused)
{
}

static const struct ccchacha20poly1305_info *
mc_refused_chacha_info(void)
{
	return NULL;
}

static int
mc_refused_chacha_init(const struct ccchacha20poly1305_info *info __unused, ccchacha20poly1305_ctx *ctx,
    const uint8_t *key __unused)
{
	cc_clear(sizeof(*ctx), ctx);
	return CCMODE_NOT_SUPPORTED;
}

static int
mc_refused_chacha_reset(const struct ccchacha20poly1305_info *info __unused, ccchacha20poly1305_ctx *ctx __unused)
{
	return CCMODE_NOT_SUPPORTED;
}

static int
mc_refused_chacha_setnonce(const struct ccchacha20poly1305_info *info __unused, ccchacha20poly1305_ctx *ctx __unused,
    const uint8_t *nonce __unused)
{
	return CCMODE_NOT_SUPPORTED;
}

static int
mc_refused_chacha_incnonce(const struct ccchacha20poly1305_info *info __unused, ccchacha20poly1305_ctx *ctx __unused,
    uint8_t *nonce __unused)
{
	return CCMODE_NOT_SUPPORTED;
}

static int
mc_refused_chacha_aad(const struct ccchacha20poly1305_info *info __unused, ccchacha20poly1305_ctx *ctx __unused,
    size_t nbytes __unused, const void *aad __unused)
{
	return CCMODE_NOT_SUPPORTED;
}

static int
mc_refused_chacha_crypt(const struct ccchacha20poly1305_info *info __unused, ccchacha20poly1305_ctx *ctx __unused,
    size_t nbytes, const void *in __unused, void *out)
{
	cc_clear(nbytes, out);
	return CCMODE_NOT_SUPPORTED;
}

static int
mc_refused_chacha_finalize(const struct ccchacha20poly1305_info *info __unused, ccchacha20poly1305_ctx *ctx __unused,
    uint8_t *tag)
{
	cc_clear(CCCHACHA20POLY1305_TAG_NBYTES, tag);
	return CCMODE_NOT_SUPPORTED;
}

static int
mc_refused_chacha_verify(const struct ccchacha20poly1305_info *info __unused, ccchacha20poly1305_ctx *ctx __unused,
    const uint8_t *tag __unused)
{
	return CCMODE_NOT_SUPPORTED;
}

static const struct ccchacha20poly1305_fns mc_refused_chacha = {
	.info = mc_refused_chacha_info,
	.init = mc_refused_chacha_init,
	.reset = mc_refused_chacha_reset,
	.setnonce = mc_refused_chacha_setnonce,
	.incnonce = mc_refused_chacha_incnonce,
	.aad = mc_refused_chacha_aad,
	.encrypt = mc_refused_chacha_crypt,
	.finalize = mc_refused_chacha_finalize,
	.decrypt = mc_refused_chacha_crypt,
	.verify = mc_refused_chacha_verify,
};

static struct crypto_functions mc_funcs = {
	.ccdigest_init_fn = ccdigest_init,
	.ccdigest_update_fn = ccdigest_update,
	.ccdigest_final_fn = mc_ccdigest_final,
	.ccdigest_fn = mc_ccdigest,
	.ccmd5_di = &mc_md5_di,
	.ccsha1_di = &mc_sha1_di,
	.ccsha384_di = &mc_sha384_di,
	.ccsha512_di = &mc_sha512_di,

	.cchmac_init_fn = cchmac_init,
	.cchmac_update_fn = cchmac_update,
	.cchmac_final_fn = cchmac_final,
	.cchmac_fn = cchmac,

	.ccaes_ecb_encrypt = &mc_aes_ecb_encrypt,
	.ccaes_ecb_decrypt = &mc_aes_ecb_decrypt,
	.ccaes_cbc_encrypt = &mc_aes_cbc_encrypt,
	.ccaes_cbc_decrypt = &mc_aes_cbc_decrypt,
	.ccaes_ctr_crypt = &mc_aes_ctr_crypt,
	.ccchacha20poly1305_fns = &mc_refused_chacha,

	.ccdes_ecb_encrypt = &mc_refused_des_ecb,
	.ccdes_ecb_decrypt = &mc_refused_des_ecb,
	.ccdes_cbc_encrypt = &mc_refused_des_cbc,
	.ccdes_cbc_decrypt = &mc_refused_des_cbc,
	.cctdes_ecb_encrypt = &mc_refused_des_ecb,
	.cctdes_ecb_decrypt = &mc_refused_des_ecb,
	.cctdes_cbc_encrypt = &mc_refused_des_cbc,
	.cctdes_cbc_decrypt = &mc_refused_des_cbc,
	.ccdes_key_is_weak_fn = mc_refused_des_key_is_weak,
	.ccdes_key_set_odd_parity_fn = mc_refused_des_key_set_odd_parity,

	.ccrng_fn = mc_ccrng,
};

void
minicrypto_init(void)
{
	const char *failed = mc_digest_selftest();

	if (failed == NULL) {
		failed = mc_aes_selftest();
	}
	if (failed != NULL) {
		panic("minicrypto: %s self-test failed", failed);
	}
	mc_funcs.ccsha256_di = ccsha256_di();
	if (register_crypto_functions(&mc_funcs) != 0) {
		return;
	}
	register_and_init_prng((struct cckprng_ctx *)(void *)prng.ctx, &prng_funcs_ours);
	printf("minicrypto: registered (md5, sha1, sha2, hmac, aes; no xts/gcm, rsa, des, chacha20-poly1305)\n");
}
