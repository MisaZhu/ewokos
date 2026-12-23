SYS_DIR=../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule
BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
CFLAGS += -Iinclude -I$(BUILD_DIR)/include
LIB = $(BUILD_DIR)/lib/libewwl.a
PALETTE = $(BUILD_DIR)/rootfs/apps/palette/palette
CRT = $(addprefix $(BUILD_DIR)/lib/,libewoksys.a libgloss.a libc.a libopenlibm.a)
.PHONY: all clean example
all: $(LIB) $(BUILD_DIR)/include/ewwl.h
ifeq ($(WAYLAND),yes)
all: $(PALETTE)
endif

$(PALETTE): $(ARCH)/palette
	@mkdir -p $(dir $@)
	cp $< $@

$(BUILD_DIR)/include/ewwl.h: include/ewwl.h
	@mkdir -p $(dir $@)
	cp $< $@

$(LIB): $(ARCH)/ewwl.o
	@mkdir -p $(dir $@)
	$(AR) rcs $@ $<

$(ARCH)/%.o: %.c include/ewwl.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

example: all $(ARCH)/palette
$(ARCH)/palette: $(ARCH)/palette.o $(LIB) $(BUILD_DIR)/lib/libsocket.a $(CRT)
	$(LD) -Ttext=100 $< -o $@ -L$(BUILD_DIR)/lib -lewwl -lsocket $(EWOK_LIBC)

clean:
	rm -f $(PALETTE) $(ARCH)/qemu_start.o $(ARCH)/qemu_start $(ARCH)/ewwl.o $(ARCH)/palette.o $(ARCH)/palette $(LIB) $(BUILD_DIR)/include/ewwl.h

.PHONY: probes
probes: example $(ARCH)/qemu_start
$(ARCH)/qemu_start: $(ARCH)/qemu_start.o $(CRT)
	$(LD) -Ttext=100 $< -o $@ -L$(BUILD_DIR)/lib $(EWOK_LIBC)
