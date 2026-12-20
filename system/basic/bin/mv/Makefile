SYS_DIR=../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
TARGET_DIR = $(BUILD_DIR)/rootfs

LDFLAGS = -L $(BUILD_DIR)/lib

CFLAGS += -I $(BUILD_DIR)/include

OBJS = $(ARCH)/mv.o

.DEFAULT_GOAL := all

all: $(TARGET_DIR)/bin/mv

$(TARGET_DIR)/bin/mv: $(OBJS) $(BUILD_DIR)/lib/libewoksys.a
	$(LD) -Ttext=100 $(OBJS) -o $(TARGET_DIR)/bin/mv $(LDFLAGS) $(EWOK_LIBC)

clean:
	rm -f $(OBJS) $(TARGET_DIR)/bin/mv