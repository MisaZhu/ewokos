SYS_DIR=../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

.DEFAULT_GOAL := all

BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
TARGET_DIR = $(BUILD_DIR)/rootfs

LDFLAGS = -L $(BUILD_DIR)/lib
CFLAGS += -I $(BUILD_DIR)/include

TRACE_OBJS = $(ARCH)/trace.o
LD_LIB_DEPS = \
	$(BUILD_DIR)/lib/libewoksys.a \
	$(BUILD_DIR)/lib/libc.a \
	$(BUILD_DIR)/lib/libgloss.a

TRACE = $(TARGET_DIR)/bin/trace

all: $(TRACE)

$(TRACE): $(TRACE_OBJS) $(LD_LIB_DEPS)
	$(LD) -Ttext=100 $(TRACE_OBJS) -o $(TRACE) $(LDFLAGS) $(EWOK_LIBC)

clean:
	rm -f $(TRACE_OBJS)
