/*
 * ARMv8 Cryptography Extensions transport crypto for sshd (see
 * ssh_hwcrypto.h for the contract and the run-time gating rationale).
 *
 * The instruction sequences mirror the proven wolfSSL ARMv8 assembly
 * (wolfcrypt/src/port/arm/armv8-sha256-asm_c.c and armv8-aes-asm.S):
 * AES-CTR runs four counter blocks interleaved so the AESE/AESMC
 * pipelines stay full, and SHA-256 uses SHA256H/H2 with the SU0/SU1
 * message schedule pipelined one group ahead. Key expansion is plain
 * FIPS-197 C with the S-box table: it runs once per packet and is
 * negligible next to the data path.
 *
 * This file is compiled with -march=armv8-a+crypto on aarch64, but the
 * instructions only ever execute after ssh_hwcrypto_available() has
 * confirmed the kernel advertised AES and SHA2, so the same binary
 * stays safe on parts without the extensions. Other architectures get
 * stubs and sshd keeps its software path.
 */
#include "ssh_hwcrypto.h"
#include <string.h>

#if defined(__aarch64__)

#include <arm_neon.h>
#ifndef SSH_HWCRYPTO_HOST_TEST
#include <ewoksys/sys.h>
#endif

int ssh_hwcrypto_available(void) {
    /* -1 = not probed yet. The race between two first callers is benign:
     * both compute the same answer from the same kernel report. */
    static int cached = -1;
    if(cached < 0) {
#if defined(SSH_HWCRYPTO_FORCE)
        /* Build targets a SoC whose cores mandate ARMv8 CE (e.g. 8gen3's
         * Cortex-X4/A720, ARMv9). EwokOS ships a separate rootfs per HW, so
         * the instruction set is a build-time fact here; no kernel query
         * needed (and it works on kernels predating cpu_features). */
        cached = 1;
#elif defined(SSH_HWCRYPTO_HOST_TEST)
        cached = 1;
#else
        sys_info_t info;
        cached = 0;
        if(sys_get_sys_info(&info) == 0) {
            uint32_t need = SYS_CPU_FEAT_AES | SYS_CPU_FEAT_SHA2;
            cached = (info.cpu_features & need) == need;
        }
#endif
    }
    return cached;
}

/* ------------------------------------------------------------------ */
/* AES-CTR                                                             */
/* ------------------------------------------------------------------ */

static const uint8_t aes_sbox[256] = {
    0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
    0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
    0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
    0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
    0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
    0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
    0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
    0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
    0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
    0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
    0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
    0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
    0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
    0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
    0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
    0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16
};

/* FIPS-197 key expansion into NEON round-key vectors (encryption only). */
static void aes_expand(const uint8_t* key, int key_bits, uint8x16_t* rk, int* nr_out) {
    int nk = key_bits / 32;
    int nr = nk + 6;
    uint8_t w[4 * 15 * 4]; /* max AES-256: 60 words */
    uint8_t rcon = 1;

    memcpy(w, key, 4 * nk);
    for(int i = nk; i < 4 * (nr + 1); i++) {
        uint8_t t[4];
        memcpy(t, w + 4 * (i - 1), 4);
        if(i % nk == 0) {
            uint8_t tmp = t[0];
            t[0] = aes_sbox[t[1]] ^ rcon;
            t[1] = aes_sbox[t[2]];
            t[2] = aes_sbox[t[3]];
            t[3] = aes_sbox[tmp];
            rcon = (uint8_t)((rcon << 1) ^ ((rcon & 0x80) ? 0x1b : 0x00));
        }
        else if(nk > 6 && i % nk == 4) {
            for(int j = 0; j < 4; j++)
                t[j] = aes_sbox[t[j]];
        }
        for(int j = 0; j < 4; j++)
            w[4 * i + j] = w[4 * (i - nk) + j] ^ t[j];
    }
    for(int r = 0; r <= nr; r++)
        rk[r] = vld1q_u8(w + 16 * r);
    *nr_out = nr;
}

static inline uint64_t be64_load(const uint8_t* p) {
    return ((uint64_t)p[0] << 56) | ((uint64_t)p[1] << 48) |
           ((uint64_t)p[2] << 40) | ((uint64_t)p[3] << 32) |
           ((uint64_t)p[4] << 24) | ((uint64_t)p[5] << 16) |
           ((uint64_t)p[6] << 8)  | (uint64_t)p[7];
}

static inline void be64_store(uint8_t* p, uint64_t v) {
    for(int i = 7; i >= 0; i--) {
        p[i] = (uint8_t)v;
        v >>= 8;
    }
}

/* Counter block as a NEON vector: register byte 0 must be the MSB of the
 * big-endian counter, so feed vcreate_u8 the byte-swapped halves. */
static inline uint8x16_t ctr_vec(uint64_t hi, uint64_t lo) {
    return vcombine_u8(vcreate_u8(__builtin_bswap64(hi)),
                       vcreate_u8(__builtin_bswap64(lo)));
}

static inline uint8x16_t aes_enc_block(uint8x16_t b, const uint8x16_t* rk, int nr) {
    /* AESE folds AddRoundKey into SubBytes+ShiftRows: rounds 0..nr-2 are
     * AESE+AESMC, round nr-1 is AESE without AESMC, and the final round key
     * is a plain EOR (same sequence as the wolfSSL AES_encrypt assembly). */
    for(int r = 0; r < nr - 1; r++)
        b = vaesmcq_u8(vaeseq_u8(b, rk[r]));
    b = vaeseq_u8(b, rk[nr - 1]);
    return veorq_u8(b, rk[nr]);
}

int ssh_hwcrypto_aes_ctr(uint8_t* data, size_t len,
        const uint8_t* key, int key_bits, uint8_t* iv) {
    uint8x16_t rk[15];
    int nr;
    uint64_t hi, lo;

    if(key_bits != 128 && key_bits != 256)
        return -1;
    aes_expand(key, key_bits, rk, &nr);
    hi = be64_load(iv);
    lo = be64_load(iv + 8);

    /* four interleaved blocks per pass keeps both AES pipes busy */
    while(len >= 64) {
        uint64_t lo1 = lo + 1, lo2 = lo + 2, lo3 = lo + 3;
        uint8x16_t b0 = ctr_vec(hi, lo);
        uint8x16_t b1 = ctr_vec(hi + (lo1 < lo), lo1);
        uint8x16_t b2 = ctr_vec(hi + (lo2 < lo), lo2);
        uint8x16_t b3 = ctr_vec(hi + (lo3 < lo), lo3);
        for(int r = 0; r < nr - 1; r++) {
            b0 = vaesmcq_u8(vaeseq_u8(b0, rk[r]));
            b1 = vaesmcq_u8(vaeseq_u8(b1, rk[r]));
            b2 = vaesmcq_u8(vaeseq_u8(b2, rk[r]));
            b3 = vaesmcq_u8(vaeseq_u8(b3, rk[r]));
        }
        b0 = veorq_u8(vaeseq_u8(b0, rk[nr - 1]), rk[nr]);
        b1 = veorq_u8(vaeseq_u8(b1, rk[nr - 1]), rk[nr]);
        b2 = veorq_u8(vaeseq_u8(b2, rk[nr - 1]), rk[nr]);
        b3 = veorq_u8(vaeseq_u8(b3, rk[nr - 1]), rk[nr]);
        vst1q_u8(data,      veorq_u8(vld1q_u8(data),      b0));
        vst1q_u8(data + 16, veorq_u8(vld1q_u8(data + 16), b1));
        vst1q_u8(data + 32, veorq_u8(vld1q_u8(data + 32), b2));
        vst1q_u8(data + 48, veorq_u8(vld1q_u8(data + 48), b3));
        uint64_t old = lo;
        lo += 4;
        hi += (lo < old);
        data += 64;
        len -= 64;
    }
    while(len >= 16) {
        uint8x16_t b = aes_enc_block(ctr_vec(hi, lo), rk, nr);
        vst1q_u8(data, veorq_u8(vld1q_u8(data), b));
        uint64_t old = lo;
        lo++;
        hi += (lo < old);
        data += 16;
        len -= 16;
    }
    if(len > 0) {
        /* partial tail block still consumes one counter value */
        uint8_t stream[16];
        vst1q_u8(stream, aes_enc_block(ctr_vec(hi, lo), rk, nr));
        for(size_t i = 0; i < len; i++)
            data[i] ^= stream[i];
        uint64_t old = lo;
        lo++;
        hi += (lo < old);
    }
    be64_store(iv, hi);
    be64_store(iv + 8, lo);
    return 0;
}

/* ------------------------------------------------------------------ */
/* SHA-256 / HMAC-SHA256                                               */
/* ------------------------------------------------------------------ */

static const uint32_t sha256_k[64] = {
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
    0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
    0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
    0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
    0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
    0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
};

/*
 * One 64-byte block. SHA256H/H2 each compress four rounds; the SU0/SU1
 * pair refreshes the message window one group ahead, exactly the
 * interleaving of the wolfSSL Transform_Sha256_Len_crypto assembly.
 */
static void sha256_block(uint32_t h[8], const uint8_t* p) {
    uint32x4_t a0 = vld1q_u32(h);
    uint32x4_t e0 = vld1q_u32(h + 4);
    uint32x4_t abcd = a0, efgh = e0;
    uint32x4_t msg[4];
    uint32x4_t t, save;

    for(int i = 0; i < 4; i++)
        msg[i] = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(p + 16 * i)));

    t = vaddq_u32(msg[0], vld1q_u32(sha256_k));
    save = abcd;
    abcd = vsha256hq_u32(abcd, efgh, t);
    efgh = vsha256h2q_u32(efgh, save, t);

    for(int g = 1; g < 16; g++) {
        int slot = (g - 1) & 3;
        if(g <= 12)
            msg[slot] = vsha256su0q_u32(msg[slot], msg[(slot + 1) & 3]);
        t = vaddq_u32(msg[g & 3], vld1q_u32(sha256_k + 4 * g));
        save = abcd;
        if(g <= 12)
            msg[slot] = vsha256su1q_u32(msg[slot], msg[(slot + 2) & 3],
                                        msg[(slot + 3) & 3]);
        abcd = vsha256hq_u32(abcd, efgh, t);
        efgh = vsha256h2q_u32(efgh, save, t);
    }
    vst1q_u32(h, vaddq_u32(abcd, a0));
    vst1q_u32(h + 4, vaddq_u32(efgh, e0));
}

typedef struct {
    uint32_t h[8];
    uint8_t buf[64];
    size_t buf_len;
    uint64_t total;
} sha256_ctx;

static void sha256_init(sha256_ctx* ctx) {
    static const uint32_t iv[8] = {
        0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,
        0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19
    };
    memcpy(ctx->h, iv, sizeof(iv));
    ctx->buf_len = 0;
    ctx->total = 0;
}

static void sha256_update(sha256_ctx* ctx, const uint8_t* data, size_t len) {
    ctx->total += len;
    if(ctx->buf_len > 0) {
        size_t need = 64 - ctx->buf_len;
        size_t take = len < need ? len : need;
        memcpy(ctx->buf + ctx->buf_len, data, take);
        ctx->buf_len += take;
        data += take;
        len -= take;
        if(ctx->buf_len == 64) {
            sha256_block(ctx->h, ctx->buf);
            ctx->buf_len = 0;
        }
    }
    while(len >= 64) {
        sha256_block(ctx->h, data);
        data += 64;
        len -= 64;
    }
    if(len > 0) {
        memcpy(ctx->buf, data, len);
        ctx->buf_len = len;
    }
}

static void sha256_final(sha256_ctx* ctx, uint8_t out[32]) {
    uint64_t bits = ctx->total * 8;
    uint8_t pad = 0x80;
    uint8_t zero = 0;
    uint8_t len_be[8];

    sha256_update(ctx, &pad, 1);
    /* sha256_update counted the padding byte; the length field must carry
     * the original message length, restored below via bits. */
    while(ctx->buf_len != 56)
        sha256_update(ctx, &zero, 1);
    be64_store(len_be, bits);
    sha256_update(ctx, len_be, 8);
    for(int i = 0; i < 8; i++) {
        uint32_t v = ctx->h[i];
        out[4 * i]     = (uint8_t)(v >> 24);
        out[4 * i + 1] = (uint8_t)(v >> 16);
        out[4 * i + 2] = (uint8_t)(v >> 8);
        out[4 * i + 3] = (uint8_t)v;
    }
}

static void sha256_hash(const uint8_t* data, size_t len, uint8_t out[32]) {
    sha256_ctx ctx;
    sha256_init(&ctx);
    sha256_update(&ctx, data, len);
    sha256_final(&ctx, out);
}

void ssh_hwcrypto_hmac_sha256(const uint8_t* key, size_t key_len,
        const uint8_t* data, size_t data_len, uint8_t out[32]) {
    uint8_t k[64];
    uint8_t pad[64];
    uint8_t inner[32];
    sha256_ctx ctx;

    memset(k, 0, sizeof(k));
    if(key_len > 64)
        sha256_hash(key, key_len, k);
    else
        memcpy(k, key, key_len);

    for(int i = 0; i < 64; i++)
        pad[i] = k[i] ^ 0x36;
    sha256_init(&ctx);
    sha256_update(&ctx, pad, 64);
    sha256_update(&ctx, data, data_len);
    sha256_final(&ctx, inner);

    for(int i = 0; i < 64; i++)
        pad[i] = k[i] ^ 0x5c;
    sha256_init(&ctx);
    sha256_update(&ctx, pad, 64);
    sha256_update(&ctx, inner, 32);
    sha256_final(&ctx, out);
}

#else /* !__aarch64__ */

int ssh_hwcrypto_available(void) {
    return 0;
}

int ssh_hwcrypto_aes_ctr(uint8_t* data, size_t len,
        const uint8_t* key, int key_bits, uint8_t* iv) {
    (void)data; (void)len; (void)key; (void)key_bits; (void)iv;
    return -1;
}

void ssh_hwcrypto_hmac_sha256(const uint8_t* key, size_t key_len,
        const uint8_t* data, size_t data_len, uint8_t out[32]) {
    (void)key; (void)key_len; (void)data; (void)data_len; (void)out;
}

#endif /* __aarch64__ */