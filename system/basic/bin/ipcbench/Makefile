SYS_DIR=../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
TARGET_DIR = $(BUILD_DIR)/rootfs

LDFLAGS = -L $(BUILD_DIR)/lib

CFLAGS += -I $(BUILD_DIR)/include

IPCBENCH_OBJS = $(ARCH)/ipcbench.o

IPCBENCH = $(TARGET_DIR)/bin/ipcbench

$(IPCBENCH): $(IPCBENCH_OBJS) \
		$(BUILD_DIR)/lib/libewoksys.a 
	$(LD) -Ttext=100 $(IPCBENCH_OBJS) -o $(IPCBENCH) $(LDFLAGS) $(EWOK_LIBC)

clean:
	rm -f $(IPCBENCH_OBJS)