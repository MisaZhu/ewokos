SYS_DIR=../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

.DEFAULT_GOAL := all

BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
TARGET_DIR = $(BUILD_DIR)/rootfs

LDFLAGS = -L $(BUILD_DIR)/lib

CFLAGS += -I $(BUILD_DIR)/include

TASK_OBJS = $(ARCH)/sysinfo.o
LD_LIB_DEPS = \
	$(BUILD_DIR)/lib/libewoksys.a \
	$(BUILD_DIR)/lib/libc.a \
	$(BUILD_DIR)/lib/libgloss.a \
	$(BUILD_DIR)/lib/libcurses.a \
	$(BUILD_DIR)/lib/libterminfo.a

TASK = $(TARGET_DIR)/bin/sysinfo

all: $(TASK)

# curses lives in gui/libs, a phase that runs after basic (or not at all
# in a basic-only profile). Build it on demand into the shared SDK so
# sysinfo links in every profile. The chain keeps -j from running two
# sub-makes in the curses dir at once; both libs/headers come from one
# sub-make invocation.
$(BUILD_DIR)/lib/libterminfo.a: $(BUILD_DIR)/lib/libcurses.a
	@test -f $@ || $(MAKE) -C $(SYS_DIR)/gui/libs/curses ARCH=$(ARCH) HW=$(HW)

$(BUILD_DIR)/lib/libcurses.a:
	$(MAKE) -C $(SYS_DIR)/gui/libs/curses ARCH=$(ARCH) HW=$(HW)

# curses.h is installed by the same sub-make: gate compilation on it
$(ARCH)/sysinfo.o: $(BUILD_DIR)/lib/libcurses.a $(BUILD_DIR)/lib/libterminfo.a

$(TASK): $(TASK_OBJS) $(LD_LIB_DEPS)
	$(LD) -Ttext=100 $(TASK_OBJS) -o $(TASK) $(LDFLAGS) -lcurses -lterminfo $(EWOK_LIBC)

clean:
	rm -f $(TASK_OBJS)
