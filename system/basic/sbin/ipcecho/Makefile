SYS_DIR=../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
TARGET_DIR = $(BUILD_DIR)/rootfs

LDFLAGS = -L $(BUILD_DIR)/lib

CFLAGS += -I $(BUILD_DIR)/include

IPCECHO_OBJS = $(ARCH)/ipcecho.o

IPCECHO = $(TARGET_DIR)/sbin/ipcecho

$(IPCECHO): $(IPCECHO_OBJS) \
		$(BUILD_DIR)/lib/libewoksys.a 
	$(LD) -Ttext=100 $(IPCECHO_OBJS) -o $(IPCECHO) $(LDFLAGS) $(EWOK_LIBC)

clean:
	rm -f $(IPCECHO_OBJS)