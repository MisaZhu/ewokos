SYS_DIR=../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

.DEFAULT_GOAL := all

BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
TARGET_DIR = $(BUILD_DIR)/rootfs

LDFLAGS = -L $(BUILD_DIR)/lib

CFLAGS += -I $(BUILD_DIR)/include

TAIL_OBJS = $(ARCH)/tail.o
LD_LIB_DEPS = \
	$(BUILD_DIR)/lib/libewoksys.a \
	$(BUILD_DIR)/lib/libc.a \
	$(BUILD_DIR)/lib/libgloss.a

TAIL = $(TARGET_DIR)/bin/tail

all: $(TAIL)

$(TAIL): $(TAIL_OBJS) $(LD_LIB_DEPS)
	$(LD) -Ttext=100 $(TAIL_OBJS) -o $(TAIL) $(LDFLAGS) $(EWOK_LIBC)

clean:
	rm -f $(TAIL_OBJS)