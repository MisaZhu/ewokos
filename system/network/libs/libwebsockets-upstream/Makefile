#
# Upstream libwebsockets v5.1.0 for EwokOS (separate from the minimal
# system/network/libs/libwebsockets used by ws_test).
#
# Source: warmcat/libwebsockets commit 5f39aa483715b813f4d85a692fcb361b5d8d0c1b
# See UPSTREAM.md for the small EwokOS-specific source changes and the
# config this source list was generated with.
#
SYS_DIR=../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
TARGET_DIR = $(BUILD_DIR)

LWS_UPSTREAM = $(TARGET_DIR)/lib/libwebsockets-upstream.a

CFLAGS += -std=gnu11 -O2 \
	-DLWS_BUILDING_STATIC -DLWS_WITH_EWOKOS=1 \
	-DWOLFSSL_USER_SETTINGS -DSO_PRIORITY=12 \
	-Icompat/generated -Icompat/include -I$(TARGET_DIR)/include -I$(TARGET_DIR)/include/wolfssl \
	-I$(SYS_DIR)/network/libs/socket/include \
	-I$(SYS_DIR)/network/libs/wolfssl/include \
	-Iupstream/include -Iupstream/lib \
	-Iupstream/lib/plat/unix -Iupstream/lib/tls \
	-Iupstream/lib/system/async-dns -Iupstream/lib/system/dnssec-crypto \
	-Iupstream/lib/system/metrics -Iupstream/lib/event-libs \
	-Iupstream/lib/event-libs/poll -Iupstream/lib/core -Iupstream/lib/misc \
	-Iupstream/lib/system -Iupstream/lib/media -Iupstream/lib/core-net \
	-Iupstream/lib/sansio -Iupstream/lib/io -Iupstream/lib/sansio/http \
	-Iupstream/lib/sansio/http/compression -Iupstream/lib/sansio/h1 \
	-Iupstream/lib/sansio/h2 -Iupstream/lib/sansio/ws \
	-Iupstream/lib/sansio/raw-skt -Iupstream/lib/io/raw-file \
	-Iupstream/lib/io/listen -Iupstream/lib/secure-streams/serialized/client \
	-include compat/include/lws_wolfssl_file_compat.h \
	-Wno-sign-compare -Wno-deprecated-declarations -Wno-unused-parameter \
	-fvisibility=hidden

LIB_SRCS = \
	upstream/lib/core-net/address.c \
	upstream/lib/core-net/async-ipc.c \
	upstream/lib/core-net/async-queue.c \
	upstream/lib/core-net/client/client.c \
	upstream/lib/core-net/proxy-v2.c \
	upstream/lib/core-net/roles.c \
	upstream/lib/core-net/sorted-usec-list.c \
	upstream/lib/core-net/txpacer.c \
	upstream/lib/core-net/wsi-timeout.c \
	upstream/lib/core/adapt.c \
	upstream/lib/core/alloc.c \
	upstream/lib/core/buflist.c \
	upstream/lib/core/context.c \
	upstream/lib/core/flow.c \
	upstream/lib/core/fragbuf.c \
	upstream/lib/core/libwebsockets.c \
	upstream/lib/core/logs.c \
	upstream/lib/core/lws_dll2.c \
	upstream/lib/core/lws_map.c \
	upstream/lib/core/region.c \
	upstream/lib/core/vfs.c \
	upstream/lib/event-libs/poll/poll.c \
	upstream/lib/io/adopt.c \
	upstream/lib/io/client/connect.c \
	upstream/lib/io/client/connect2.c \
	upstream/lib/io/client/connect3.c \
	upstream/lib/io/client/sort-dns.c \
	upstream/lib/io/client/transport.c \
	upstream/lib/io/lejp-conf.c \
	upstream/lib/io/listen/ops-listen.c \
	upstream/lib/io/network.c \
	upstream/lib/io/output.c \
	upstream/lib/io/peer-stack.c \
	upstream/lib/io/pipe/ops-pipe.c \
	upstream/lib/io/pollfd.c \
	upstream/lib/io/raw-file/ops-raw-file.c \
	upstream/lib/io/roles.c \
	upstream/lib/io/service.c \
	upstream/lib/io/sorted-usec-list.c \
	upstream/lib/io/vhost.c \
	upstream/lib/misc/base64-decode.c \
	upstream/lib/misc/cache-ttl/file.c \
	upstream/lib/misc/cache-ttl/heap.c \
	upstream/lib/misc/cache-ttl/lws-cache-ttl.c \
	upstream/lib/misc/dir-notify/dir-notify.c \
	upstream/lib/misc/dir.c \
	upstream/lib/misc/lws-crc32.c \
	upstream/lib/misc/lws-ring.c \
	upstream/lib/misc/lwsac/cached-file.c \
	upstream/lib/misc/lwsac/lwsac.c \
	upstream/lib/misc/prng.c \
	upstream/lib/plat/unix/unix-caps.c \
	upstream/lib/plat/unix/unix-fds.c \
	upstream/lib/plat/unix/unix-file.c \
	upstream/lib/plat/unix/unix-init.c \
	upstream/lib/plat/unix/unix-misc.c \
	upstream/lib/plat/unix/unix-pipe.c \
	upstream/lib/plat/unix/unix-service.c \
	upstream/lib/plat/unix/unix-sockets.c \
	upstream/lib/sansio/client-connect4.c \
	upstream/lib/sansio/close.c \
	upstream/lib/sansio/dummy-callback.c \
	upstream/lib/sansio/h1/ops-h1.c \
	upstream/lib/sansio/h2/hpack.c \
	upstream/lib/sansio/h2/http2.c \
	upstream/lib/sansio/h2/ops-h2.c \
	upstream/lib/sansio/http/client/altsvc.c \
	upstream/lib/sansio/http/client/client-http.c \
	upstream/lib/sansio/http/cookie.c \
	upstream/lib/sansio/http/date.c \
	upstream/lib/sansio/http/header.c \
	upstream/lib/sansio/http/parsers.c \
	upstream/lib/sansio/http/server/lws-spa.c \
	upstream/lib/sansio/http/server/server.c \
	upstream/lib/sansio/output.c \
	upstream/lib/sansio/raw-skt/ops-raw-skt.c \
	upstream/lib/sansio/socks5-client.c \
	upstream/lib/sansio/vhost.c \
	upstream/lib/sansio/ws/client-parser-ws.c \
	upstream/lib/sansio/ws/client-ws.c \
	upstream/lib/sansio/ws/ops-ws.c \
	upstream/lib/sansio/ws/server-ws.c \
	upstream/lib/sansio/wsi-state.c \
	upstream/lib/sansio/wsi.c \
	upstream/lib/system/policy.c \
	upstream/lib/system/stdin.c \
	upstream/lib/system/system.c \
	upstream/lib/tls/chacha.c \
	upstream/lib/tls/lws-genchacha.c \
	upstream/lib/tls/lws-gencrypto-common.c \
	upstream/lib/tls/lws-genec-common.c \
	upstream/lib/tls/openssl/lws-genaes.c \
	upstream/lib/tls/openssl/lws-gencrypto.c \
	upstream/lib/tls/openssl/lws-genec.c \
	upstream/lib/tls/openssl/lws-genhash.c \
	upstream/lib/tls/openssl/lws-genrsa.c \
	upstream/lib/tls/openssl/openssl-client.c \
	upstream/lib/tls/openssl/openssl-server.c \
	upstream/lib/tls/openssl/openssl-ssl.c \
	upstream/lib/tls/openssl/openssl-tls.c \
	upstream/lib/tls/openssl/openssl-x509.c \
	upstream/lib/tls/poly1305.c \
	upstream/lib/tls/tls-cert-watch.c \
	upstream/lib/tls/tls-client.c \
	upstream/lib/tls/tls-network.c \
	upstream/lib/tls/tls-server.c \
	upstream/lib/tls/tls.c


LIB_OBJS = $(addprefix $(ARCH)/,$(LIB_SRCS:.c=.o))
# sansIO sources compile with the IO seam wrappers, exactly as upstream CMake
# does; without this they would reference lws_io_* as external symbols.
SANSIO_OBJS = $(filter $(ARCH)/upstream/lib/sansio/%,$(LIB_OBJS))
$(SANSIO_OBJS): CFLAGS += -DLWS_SANSIO_CHECK
COMPAT_OBJS = $(ARCH)/compat/lws_ewokos_compat.o

all: $(LWS_UPSTREAM)

$(LWS_UPSTREAM): $(LIB_OBJS) $(COMPAT_OBJS)
	rm -f $(LWS_UPSTREAM)
	$(AR) rcs $(LWS_UPSTREAM) $(LIB_OBJS) $(COMPAT_OBJS)
	mkdir -p $(TARGET_DIR)/include/libwebsockets-upstream/libwebsockets
	mkdir -p $(TARGET_DIR)/include/libwebsockets-upstream/wolfssl
	cp upstream/include/libwebsockets.h $(TARGET_DIR)/include/libwebsockets-upstream/
	cp upstream/include/libwebsockets/*.h $(TARGET_DIR)/include/libwebsockets-upstream/libwebsockets/
	cp compat/generated/lws_config.h $(TARGET_DIR)/include/libwebsockets-upstream/
	cp compat/include/wolfssl/options.h $(TARGET_DIR)/include/libwebsockets-upstream/wolfssl/

# The vendored public headers use <libwebsockets/...>; consumers add
# -I$(SDK_DIR)/include/libwebsockets-upstream, which keeps them separate from
# the minimal libwebsockets headers.

clean:
	rm -f $(LIB_OBJS) $(COMPAT_OBJS) $(LWS_UPSTREAM)
	rm -rf $(TARGET_DIR)/include/libwebsockets-upstream

# Optional smoke binary; not part of `all`.  Requires the SDK libs to have
# been built (socket, wolfssl, ewoksys, libc, libgloss).
SMOKE = $(TARGET_DIR)/rootfs/bin/lws_smoke
SMOKE_CFLAGS = -march=armv8-a -mno-outline-atomics -O2 -D__ewokos__=1 \
	-DWOLFSSL_USER_SETTINGS \
	-I$(TARGET_DIR)/include/libwebsockets-upstream \
	-I$(TARGET_DIR)/include -I$(TARGET_DIR)/include/wolfssl
SMOKE_LIBS = -Wl,--start-group -lwebsockets-upstream -lwolfssl -lsocket \
	-lewoksys -lc -lgloss -lopenlibm -lgcc -Wl,--end-group

smoke: $(SMOKE)

CLIENT_TESTS = $(TARGET_DIR)/rootfs/bin/lws_http_client \
	$(TARGET_DIR)/rootfs/bin/lws_ws_client

clients: $(CLIENT_TESTS)

$(TARGET_DIR)/rootfs/bin/lws_http_client: tests/lws_http_client.c $(LWS_UPSTREAM)
	@mkdir -p $(dir $@)
	$(CC) $(SMOKE_CFLAGS) -c $< -o $(ARCH)/lws_http_client.o
	$(CC) -nostartfiles -Wl,-e,_start -Wl,-Ttext=100 \
		-L$(TARGET_DIR)/lib $(ARCH)/lws_http_client.o -o $@ $(SMOKE_LIBS)

$(TARGET_DIR)/rootfs/bin/lws_ws_client: tests/lws_ws_client.c $(LWS_UPSTREAM)
	@mkdir -p $(dir $@)
	$(CC) $(SMOKE_CFLAGS) -c $< -o $(ARCH)/lws_ws_client.o
	$(CC) -nostartfiles -Wl,-e,_start -Wl,-Ttext=100 \
		-L$(TARGET_DIR)/lib $(ARCH)/lws_ws_client.o -o $@ $(SMOKE_LIBS)

$(SMOKE): tests/lws_smoke.c $(LWS_UPSTREAM)
	@mkdir -p $(dir $@)
	$(CC) $(SMOKE_CFLAGS) -c $< -o $(ARCH)/lws_smoke.o
	$(CC) -nostartfiles -Wl,-e,_start -Wl,-Ttext=100 \
		-L$(TARGET_DIR)/lib $(ARCH)/lws_smoke.o -o $@ $(SMOKE_LIBS)

.PHONY: all clean smoke clients
