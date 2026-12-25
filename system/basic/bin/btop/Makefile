SYS_DIR = ../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
BTOP = $(BUILD_DIR)/rootfs/bin/btop
CFLAGS += -I$(BUILD_DIR)/include
OBJS = $(ARCH)/main.o $(ARCH)/data.o $(ARCH)/ui.o

$(BTOP): $(OBJS) $(BUILD_DIR)/lib/libewoksys.a $(BUILD_DIR)/lib/libc.a
	$(LD) -Ttext=100 $(OBJS) -o $@ -L$(BUILD_DIR)/lib $(EWOK_LIBC)

$(OBJS): btop.h
clean:
	rm -f $(OBJS) $(OBJS:.o=.d) $(BTOP)
