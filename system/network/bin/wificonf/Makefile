TASK = wificonf
TASK_OBJS = $(ARCH)/wificonf.o

SYS_DIR=../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
TARGET_DIR = $(BUILD_DIR)/rootfs

LDFLAGS = -L $(BUILD_DIR)/lib
CFLAGS += -I $(BUILD_DIR)/include

all: $(TASK)

# curses lives in gui/libs, a phase that runs after network (or not at all
# in a network-only profile). Build it on demand into the shared SDK so
# wificonf links in every profile. The chain keeps -j from running two
# sub-makes in the curses dir at once; both libs/headers come from one
# sub-make invocation.
$(BUILD_DIR)/lib/libterminfo.a: $(BUILD_DIR)/lib/libcurses.a
	@test -f $@ || $(MAKE) -C $(SYS_DIR)/gui/libs/curses ARCH=$(ARCH) HW=$(HW)

$(BUILD_DIR)/lib/libcurses.a:
	$(MAKE) -C $(SYS_DIR)/gui/libs/curses ARCH=$(ARCH) HW=$(HW)

# curses.h is installed by the same sub-make: gate compilation on it
$(ARCH)/wificonf.o: $(BUILD_DIR)/lib/libcurses.a $(BUILD_DIR)/lib/libterminfo.a

$(TASK): $(TASK_OBJS) \
		$(BUILD_DIR)/lib/libewoksys.a \
		$(BUILD_DIR)/lib/libcurses.a \
		$(BUILD_DIR)/lib/libterminfo.a \
		$(BUILD_DIR)/lib/libtinyjson.a
	mkdir -p $(TARGET_DIR)/bin
	$(LD) -Ttext=100 $(TASK_OBJS) -o $(TARGET_DIR)/bin/$(TASK) $(LDFLAGS) -lcurses -lterminfo -ltinyjson $(EWOK_LIBC)

clean:
	rm -f $(TASK_OBJS) $(TARGET_DIR)/bin/$(TASK)
