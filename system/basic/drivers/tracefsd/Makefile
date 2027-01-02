SYS_DIR=../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
TARGET_DIR = $(BUILD_DIR)/rootfs

LDFLAGS = -L $(BUILD_DIR)/lib

CFLAGS += -I $(BUILD_DIR)/include

TRACEFSD_OBJS = $(ARCH)/tracefsd.o

TRACEFSD = $(TARGET_DIR)/drivers/tracefsd

$(TRACEFSD): $(TRACEFSD_OBJS) \
		$(BUILD_DIR)/lib/libewoksys.a
	$(LD) -Ttext=100 $(TRACEFSD_OBJS) -o $(TRACEFSD) $(LDFLAGS) $(EWOK_LIBC)

clean:
	rm -f $(TRACEFSD_OBJS)
