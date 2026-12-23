/*
 * HTTPS/HTTP 1.1 client smoke test for libwebsockets-upstream on EwokOS.
 *
 * Expects a server on 10.0.2.2:18443 and the test CA at
 * /home/root/test-ca.pem (QEMU user networking).  Run it after the guest
 * network has finished initializing.
 */
#include <stdio.h>
#include <string.h>
#include <libwebsockets.h>

static int done;
static int status;
static size_t body_len;
static char body[256];

static int cb(struct lws *wsi, enum lws_callback_reasons reason,
              void *user, void *in, size_t len) {
    (void)user;
    switch (reason) {
    case LWS_CALLBACK_CLIENT_CONNECTION_ERROR:
        printf("http client: connection error: %s\n",
               in ? (char *)in : "(null)");
        done = 1;
        break;
    case LWS_CALLBACK_ESTABLISHED_CLIENT_HTTP:
        status = (int)lws_http_client_http_response(wsi);
        break;
    case LWS_CALLBACK_RECEIVE_CLIENT_HTTP_READ:
        if (body_len + len < sizeof(body)) {
            memcpy(body + body_len, in, len);
            body_len += len;
            body[body_len] = '\0';
        }
        return 0;
    case LWS_CALLBACK_RECEIVE_CLIENT_HTTP: {
        char buf[1024 + LWS_PRE];
        char *px = buf + LWS_PRE;
        int lenx = (int)sizeof(buf) - LWS_PRE;
        if (lws_http_client_read(wsi, &px, &lenx) < 0)
            return -1;
        if (lenx > 0 && body_len + (size_t)lenx < sizeof(body)) {
            memcpy(body + body_len, px, (size_t)lenx);
            body_len += (size_t)lenx;
            body[body_len] = '\0';
        }
        lws_callback_on_writable(wsi);
        break;
    }
    case LWS_CALLBACK_COMPLETED_CLIENT_HTTP:
    case LWS_CALLBACK_CLOSED_CLIENT_HTTP:
        done = 1;
        break;
    default:
        break;
    }
    return 0;
}

static const struct lws_protocols protocols[] = {
    { "http", cb, 0, 0 },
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
        printf("http client: context failed\n");
        return 1;
    }

    memset(&ci, 0, sizeof(ci));
    ci.context = ctx;
    ci.address = "10.0.2.2";
    ci.port = 18443;
    ci.path = "/hello";
    ci.host = ci.address;
    ci.origin = ci.address;
    ci.method = "GET";
    ci.protocol = protocols[0].name;
    ci.ssl_connection = LCCSCF_USE_SSL;
    ci.alpn = "http/1.1";

    if (lws_client_connect_via_info(&ci) == NULL) {
        printf("http client: connect call failed\n");
        lws_context_destroy(ctx);
        return 1;
    }

    for (int i = 0; i < 300 && !done; i++)
        lws_service(ctx, 100);

    printf("http client: status=%d body=%s\n", status, body);
    lws_context_destroy(ctx);
    return status == 200 && strcmp(body, "hello-tls") == 0 ? 0 : 1;
}
