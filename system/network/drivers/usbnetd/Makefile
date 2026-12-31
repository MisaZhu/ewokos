SYS_DIR=../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
TARGET_DIR = $(BUILD_DIR)/rootfs

LDFLAGS = -L $(BUILD_DIR)/lib

CFLAGS += -I $(BUILD_DIR)/include

USBNETD_OBJS = $(ARCH)/usbnetd.o

USBNETD = $(TARGET_DIR)/drivers/usbnetd

$(USBNETD): $(USBNETD_OBJS) \
		$(BUILD_DIR)/lib/libewoksys.a
	$(LD) -Ttext=100 $(USBNETD_OBJS) -o $(USBNETD) $(LDFLAGS) $(EWOK_LIBC)

clean:
	rm -f $(USBNETD_OBJS)