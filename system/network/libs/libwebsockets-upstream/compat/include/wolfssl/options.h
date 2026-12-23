#ifndef LWS_SHIM_WOLFSSL_OPTIONS_H
#define LWS_SHIM_WOLFSSL_OPTIONS_H
/* EwokOS builds wolfSSL with WOLFSSL_USER_SETTINGS and does not ship the
 * generated options.h.  Pull in the same configuration explicitly. */
#include <user_settings.h>
#endif
