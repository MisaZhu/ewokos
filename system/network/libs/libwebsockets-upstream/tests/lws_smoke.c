/* Minimal context create/destroy test for libwebsockets-upstream on EwokOS. */
#include <stdio.h>
#include <string.h>
#include <libwebsockets.h>

int main(void) {
    struct lws_context_creation_info info;

    memset(&info, 0, sizeof(info));
    info.port = CONTEXT_PORT_NO_LISTEN;
    info.options = LWS_SERVER_OPTION_DO_SSL_GLOBAL_INIT;

    printf("lws-upstream: creating context\n");
    struct lws_context *ctx = lws_create_context(&info);
    printf("lws-upstream: ctx=%p\n", (void *)ctx);
    if (ctx == NULL)
        return 1;

    lws_context_destroy(ctx);
    printf("lws-upstream: ok\n");
    return 0;
}
