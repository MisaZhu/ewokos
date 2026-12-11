SYS_DIR=../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
TARGET_DIR = $(BUILD_DIR)/rootfs

LDFLAGS = -L $(BUILD_DIR)/lib
CFLAGS += -I $(BUILD_DIR)/include

BOOT_OBJS = $(ARCH)/boot.o $(ARCH)/readfs.o
BOOT = $(TARGET_DIR)/sbin/boot

$(BOOT): $(BOOT_OBJS) \
		$(BUILD_DIR)/lib/libewoksys.a \
		$(BUILD_DIR)/lib/libbsp.a \
		$(BUILD_DIR)/lib/libsd.a \
		$(BUILD_DIR)/lib/libext3.a \
		$(BUILD_DIR)/lib/libext2.a
	$(LD) -Ttext=100 $(BOOT_OBJS) -o $(BOOT) $(LDFLAGS) $(BSP_LFLAGS) -lsd -lext3 -lext2 $(EWOK_LIBC)

$(ARCH)/readfs.o: ../init/readfs.c
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -fr $(BOOT) $(BOOT_OBJS)
