/*
 * WSS/WebSocket client smoke test for libwebsockets-upstream on EwokOS.
 *
 * Expects an echo server on 10.0.2.2:18444 and the test CA at
 * /home/root/test-ca.pem (QEMU user networking).
 */
#include <stdio.h>
#include <string.h>
#include <libwebsockets.h>

static int done, established, sent, received;

static int cb(struct lws *wsi, enum lws_callback_reasons reason,
              void *user, void *in, size_t len) {
    (void)user;
    switch (reason) {
    case LWS_CALLBACK_CLIENT_CONNECTION_ERROR:
        printf("ws client: connection error: %s\n",
               in ? (char *)in : "(null)");
        done = 1;
        break;
    case LWS_CALLBACK_CLIENT_ESTABLISHED:
        established = 1;
        lws_callback_on_writable(wsi);
        break;
    case LWS_CALLBACK_CLIENT_WRITEABLE:
        if (!sent) {
            unsigned char buf[LWS_PRE + 16];
            const char *msg = "hello-ws";
            memcpy(buf + LWS_PRE, msg, strlen(msg));
            if (lws_write(wsi, buf + LWS_PRE, strlen(msg),
                          LWS_WRITE_TEXT) > 0)
                sent = 1;
        }
        break;
    case LWS_CALLBACK_CLIENT_RECEIVE:
        printf("ws client: echo=%.*s\n", (int)len, (char *)in);
        received = 1;
        lws_close_reason(wsi, LWS_CLOSE_STATUS_NORMAL, NULL, 0);
        done = 1;
        break;
    case LWS_CALLBACK_CLOSED:
        done = 1;
        break;
    default:
        break;
    }
    return 0;
}

static const struct lws_protocols protocols[] = {
    { "lws-ws-local", cb, 0, 0 },
    LWS_PROTOCOL_LIST_TERM
};

int main(void) {
    struct lws_context_creation_info info;
    struct lws_client_connect_info ci;

    memset(&info, 0, sizeof(info));
    info.port = CONTEXT_PORT_NO_LISTEN;
    info.protocols = protocols;
    info.options = LWS_SERVER_OPTION_DO_SSL_GLOBAL_INIT;
    info.client_ssl_ca_filepath = "/home/root/test-ca.pem";
    lws_set_log_level(LLL_ERR | LLL_WARN, NULL);

    struct lws_context *ctx = lws_create_context(&info);
    if (ctx == NULL) {
        printf("ws client: context failed\n");
        return 1;
    }

    memset(&ci, 0, sizeof(ci));
    ci.context = ctx;
    ci.address = "10.0.2.2";
    ci.port = 18444;
    ci.path = "/";
    ci.host = ci.address;
    ci.origin = ci.address;
    /* method must stay NULL: lws treats a set method as plain HTTP */
    ci.protocol = "lws-ws-proto";
    ci.local_protocol_name = protocols[0].name;
    ci.ssl_connection = LCCSCF_USE_SSL;

    if (lws_client_connect_via_info(&ci) == NULL) {
        printf("ws client: connect call failed\n");
        lws_context_destroy(ctx);
        return 1;
    }

    for (int i = 0; i < 300 && !done; i++)
        lws_service(ctx, 100);

    printf("ws client: established=%d sent=%d received=%d\n",
           established, sent, received);
    lws_context_destroy(ctx);
    return established && sent && received ? 0 : 1;
}
