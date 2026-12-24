SYS_DIR=../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
TARGET_DIR = $(BUILD_DIR)

LDFLAGS = -L $(TARGET_DIR)/lib

CFLAGS += -Iinclude -I $(TARGET_DIR)/include

LIB_SOCKET_OBJS = $(ARCH)/src/socket.o $(ARCH)/src/inet_ntoa.o $(ARCH)/src/inet_ntop.o $(ARCH)/src/inet_pton.o $(ARCH)/src/netdb.o

SOCKET = $(TARGET_DIR)/lib/libsocket.a

$(SOCKET): $(LIB_SOCKET_OBJS)
	$(AR) rcs $(SOCKET) $(LIB_SOCKET_OBJS)
	cp -r include/* $(TARGET_DIR)/include

clean:
	rm -f $(LIB_SOCKET_OBJS)
	rm -f $(SOCKET) $(ARCH)/unixsocktest.o $(ARCH)/unixsocktest
	rm -f $(ARCH)/servicecheck.o $(ARCH)/servicecheck $(ARCH)/wlshmtest.o $(ARCH)/wlshmtest

$(ARCH)/unixsocktest: $(ARCH)/unixsocktest.o $(SOCKET) $(TARGET_DIR)/lib/libewoksys.a
	$(LD) -Ttext=100 $< -o $@ $(LDFLAGS) -lsocket $(EWOK_LIBC)

$(ARCH)/servicecheck: $(ARCH)/servicecheck.o $(SOCKET) $(TARGET_DIR)/lib/libewoksys.a
	$(LD) -Ttext=100 $< -o $@ $(LDFLAGS) -lsocket $(EWOK_LIBC)

$(ARCH)/wlshmtest: $(ARCH)/wlshmtest.o $(SOCKET) $(TARGET_DIR)/lib/libewoksys.a
	$(LD) -Ttext=100 $< -o $@ $(LDFLAGS) -lsocket $(EWOK_LIBC)
