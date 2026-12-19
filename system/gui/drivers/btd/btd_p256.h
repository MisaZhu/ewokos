#ifndef BTD_P256_H
#define BTD_P256_H

#include <stdint.h>

int btd_p256_public_key(const uint8_t priv[32], uint8_t pub[64]);
int btd_p256_shared_secret(const uint8_t priv[32], const uint8_t peer_pub[64],
        uint8_t secret[32]);
int btd_p256_scalar_valid(const uint8_t priv[32]);

#endif
