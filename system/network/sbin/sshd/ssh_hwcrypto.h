#ifndef SSH_HWCRYPTO_H
#define SSH_HWCRYPTO_H

#include <stdint.h>
#include <stddef.h>

/*
 * Hardware transport crypto for the SSH binary packet layer.
 *
 * The software path (wolfSSL table AES through the OpenSSL-compat layer,
 * one 16-byte call per block) measures ~33 MB/s for AES-128-CTR plus
 * ~150 MB/s for HMAC-SHA256 on 8gen3: ~1.2 ms per 32 KB channel packet,
 * which is most of sshd's CPU during a transfer and caps scp well below
 * what the TCP path delivers. ARMv8 Cryptography Extensions do the same
 * work in a few percent of that.
 *
 * Availability is a run-time decision: one aarch64 binary runs on SoCs
 * with the extensions (8gen3, orin) and without (Raspberry Pi), and user
 * space cannot read the ID registers itself, so the kernel reports them in
 * sys_info_t.cpu_features. Kernels predating that field report 0 and the
 * caller must stay on the software path. A build that targets a single
 * known-CE SoC (EwokOS ships a per-HW rootfs) may define SSH_HWCRYPTO_FORCE
 * to skip the query; 8gen3 does this so it works on older kernels too.
 */

/* nonzero when AES and SHA2 instructions are present and usable */
int ssh_hwcrypto_available(void);

/*
 * AES-CTR in place, same contract as the software ssh_aes_ctr_crypt():
 * key_bits 128 or 256, iv is the 128-bit big-endian counter block and is
 * advanced by the number of blocks consumed (a partial tail block counts
 * as one). Returns 0, or -1 for an unsupported key size.
 */
int ssh_hwcrypto_aes_ctr(uint8_t* data, size_t len,
        const uint8_t* key, int key_bits, uint8_t* iv);

/* HMAC-SHA256, key_len <= 64 (SSH MAC keys are 32 bytes) */
void ssh_hwcrypto_hmac_sha256(const uint8_t* key, size_t key_len,
        const uint8_t* data, size_t data_len, uint8_t out[32]);

#endif
