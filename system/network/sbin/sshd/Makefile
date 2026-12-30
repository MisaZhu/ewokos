SYS_DIR=../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
TARGET_DIR = $(BUILD_DIR)/rootfs

LDFLAGS = -L $(BUILD_DIR)/lib -lwolfssl
CFLAGS += -I $(BUILD_DIR)/include -I $(BUILD_DIR)/include/wolfssl -DWOLFSSL_USER_SETTINGS -DSSHD_DEBUG

TASK_OBJS = $(ARCH)/sshd.o $(ARCH)/sftp-core.o $(ARCH)/ssh_hwcrypto.o
SFTP_SERVER_OBJS = $(ARCH)/sftp-server.o $(ARCH)/sftp-core.o

# The ARMv8 CE intrinsics need the crypto extension enabled at assembly
# time; execution stays run-time gated by the kernel cpu_features report,
# so the same binary is safe on parts without the extensions.
ifeq ($(ARCH),aarch64)
HWCRYPTO_FLAGS = -march=armv8-a+crypto
# 8gen3's Cortex-X4/A720 (ARMv9) mandate AES/SHA2, and EwokOS ships a
# per-HW rootfs, so enable the hw path at build time -- it also works on
# kernels predating the cpu_features report. Other HWs fall back to the
# run-time kernel query (software path until that kernel is deployed).
ifeq ($(HW),8gen3)
HWCRYPTO_FLAGS += -DSSH_HWCRYPTO_FORCE
endif
endif

TASK = $(TARGET_DIR)/sbin/sshd
SFTP_SERVER = $(TARGET_DIR)/sbin/sftp-server

all: $(TASK) $(SFTP_SERVER)

$(TASK): $(TASK_OBJS) $(BUILD_DIR)/lib/libewoksys.a \
		$(BUILD_DIR)/lib/libsocket.a \
		$(BUILD_DIR)/lib/libwolfssl.a \
		$(BUILD_DIR)/lib/libopenlibm.a
	$(LD) -Ttext=100 $(TASK_OBJS) -o $(TASK) $(LDFLAGS) -lsocket -lopenlibm $(EWOK_LIBC)

$(SFTP_SERVER): $(SFTP_SERVER_OBJS) $(BUILD_DIR)/lib/libewoksys.a \
		$(BUILD_DIR)/lib/libopenlibm.a
	$(LD) -Ttext=100 $(SFTP_SERVER_OBJS) -o $(SFTP_SERVER) -L $(BUILD_DIR)/lib $(EWOK_LIBC)

$(ARCH)/sftp-core.o: sftp-core.c sftp-core.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c -o $@ sftp-core.c

$(ARCH)/ssh_hwcrypto.o: ssh_hwcrypto.c ssh_hwcrypto.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(HWCRYPTO_FLAGS) -c -o $@ ssh_hwcrypto.c

$(ARCH)/sftp-server.o: sftp-server.c sftp-core.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c -o $@ sftp-server.c

clean:
	rm -f $(TASK_OBJS)
	rm -f $(SFTP_SERVER_OBJS)
	rm -f $(TASK)
	rm -f $(SFTP_SERVER)
