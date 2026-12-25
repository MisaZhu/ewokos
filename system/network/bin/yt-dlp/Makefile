SYS_DIR = ../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
TARGET_DIR = $(BUILD_DIR)/rootfs
CFLAGS += -I$(BUILD_DIR)/include -DWOLFSSL_USER_SETTINGS
TASK = $(TARGET_DIR)/bin/yt-dlp
CA = $(TARGET_DIR)/etc/yt-dlp.pem
ROOTS = ../../libs/wolfssl/wolfcrypt/src/port/Espressif/esp_crt_bundle/cacrt_all.pem

all: $(TASK) $(CA)

$(TASK): $(ARCH)/main.o $(BUILD_DIR)/lib/libwolfssl.a $(BUILD_DIR)/lib/libsocket.a
	$(LD) -Ttext=100 $< -o $@ -L$(BUILD_DIR)/lib -lwolfssl -lsocket $(EWOK_LIBC)

$(CA): $(ROOTS)
	@mkdir -p $(dir $@)
	@cp $< $@

clean:
	rm -f $(ARCH)/main.o $(TASK) $(CA)
