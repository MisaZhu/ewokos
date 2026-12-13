#ifndef MD5_H
#define MD5_H

#include <ewoksys/ewokdef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MD5_DIGEST_SIZE 16

/* Hash from the current offset through EOF without closing fd.
 * Early EOF before a regular file's initial size is an error.
 * Return 0 on success or -1 on failure, leaving digest unchanged on failure. */
int md5_encode_fd(int fd, uint8_t digest[MD5_DIGEST_SIZE]);
void md5_encode(const uint8_t *initial_msg, uint32_t initial_len, uint8_t *digest);
const char* md5_encode_str(const uint8_t *initial_msg, uint32_t initial_len);

#ifdef __cplusplus
}
#endif

#endif
