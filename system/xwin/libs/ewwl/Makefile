SYS_DIR=../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule
BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
CFLAGS += -Iinclude -I$(BUILD_DIR)/include
ifeq ($(EW_P5_TRACE),yes)
CFLAGS += -DEW_P5_TRACE
endif
ifeq ($(EW_P5_FULL),yes)
CFLAGS += -DEW_P5_FULL
endif
.DEFAULT_GOAL := all
LIB = $(BUILD_DIR)/lib/libewwl.a
PALETTE = $(BUILD_DIR)/rootfs/apps/palette/palette
DAILY = $(BUILD_DIR)/rootfs/apps/daily/daily
DAILY_OBJS = $(ARCH)/daily.o $(ARCH)/daily_files.o $(ARCH)/daily_tools.o
CRT = $(addprefix $(BUILD_DIR)/lib/,libewoksys.a libgloss.a libc.a libopenlibm.a)
.PHONY: all clean example
all: $(LIB) $(BUILD_DIR)/include/ewwl.h
ifeq ($(WAYLAND),yes)
all: $(PALETTE) $(DAILY)
endif

$(ARCH)/ewwl.o: ../../apps/ewwayd/desktop-api.h ../../apps/ewwayd/theme.h ../../apps/ewwayd/theme-ink.h
$(ARCH)/palette.o: ../../apps/ewwayd/theme.h ../../apps/ewwayd/theme-ink.h
$(DAILY_OBJS): daily.h ../../apps/ewwayd/theme.h ../../apps/ewwayd/theme-ink.h
$(DAILY): $(DAILY_OBJS) $(LIB) $(BUILD_DIR)/lib/libsocket.a $(BUILD_DIR)/lib/libgraph.a $(BUILD_DIR)/lib/libfont.a $(CRT)
	@mkdir -p $(dir $@)
	$(LD) -Ttext=100 $(DAILY_OBJS) -o $@ -L$(BUILD_DIR)/lib -lewwl -lsocket $(EWOK_LIB_GRAPH) $(EWOK_LIBC)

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
	rm -f $(DAILY) $(DAILY_OBJS) $(ARCH)/config.cfg* $(ARCH)/input_test.o $(ARCH)/input_test $(ARCH)/windows_test.o $(ARCH)/windows_test $(ARCH)/damage_test.o $(ARCH)/damage_test $(PALETTE) $(ARCH)/qemu_start.o $(ARCH)/qemu_start $(ARCH)/ewwl.o $(ARCH)/palette.o $(ARCH)/palette $(LIB) $(BUILD_DIR)/include/ewwl.h

.PHONY: probes
probes: $(ARCH)/input_test $(ARCH)/windows_test example $(ARCH)/qemu_start $(ARCH)/damage_test
$(ARCH)/input_test $(ARCH)/windows_test $(ARCH)/damage_test: $(ARCH)/%: $(ARCH)/%.o $(LIB) $(BUILD_DIR)/lib/libsocket.a $(CRT)
	$(LD) -Ttext=100 $< -o $@ -L$(BUILD_DIR)/lib -lewwl -lsocket $(EWOK_LIBC)
$(ARCH)/qemu_start: $(ARCH)/qemu_start.o $(CRT)
	$(LD) -Ttext=100 $< -o $@ -L$(BUILD_DIR)/lib $(EWOK_LIBC)

# GNU Make 3.81 compares whole seconds. Force recompilation and relinking
# on a mode change even if it happens in the same second as the last build.
P5_MODE = trace=$(EW_P5_TRACE) full=$(EW_P5_FULL)
P5_CONFIG = $(ARCH)/config.cfg
ifneq ($(shell cat $(P5_CONFIG) 2>/dev/null),$(P5_MODE))
.PHONY: changed-p5-mode
$(DAILY) $(DAILY_OBJS) $(ARCH)/ewwl.o $(LIB) $(ARCH)/palette $(ARCH)/damage_test $(ARCH)/input_test $(ARCH)/windows_test $(PALETTE): changed-p5-mode
changed-p5-mode:
	@mkdir -p $(ARCH)
	@echo "$(P5_MODE)" > $(P5_CONFIG)
endif

$(ARCH)/ewwl.o: ../../apps/ewwayd/settings-api.h ../../apps/ewwayd/shortcuts.h
