SYS_DIR=../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
TARGET_DIR = $(BUILD_DIR)/rootfs

LDFLAGS = -L $(BUILD_DIR)/lib

CFLAGS += -I $(BUILD_DIR)/include

SVCINFO_OBJS = $(ARCH)/svcinfo.o

SVCINFO = $(TARGET_DIR)/bin/svcinfo

all: $(SVCINFO)

# curses lives in gui/libs, a phase that runs after basic (or not at all
# in a basic-only profile). Build it on demand into the shared SDK so
# svcinfo links in every profile. The chain keeps -j from running two
# sub-makes in the curses dir at once; both libs/headers come from one
# sub-make invocation.
$(BUILD_DIR)/lib/libterminfo.a: $(BUILD_DIR)/lib/libcurses.a
	@test -f $@ || $(MAKE) -C $(SYS_DIR)/gui/libs/curses ARCH=$(ARCH) HW=$(HW)

$(BUILD_DIR)/lib/libcurses.a:
	$(MAKE) -C $(SYS_DIR)/gui/libs/curses ARCH=$(ARCH) HW=$(HW)

# curses.h is installed by the same sub-make: gate compilation on it
$(ARCH)/svcinfo.o: $(BUILD_DIR)/lib/libcurses.a $(BUILD_DIR)/lib/libterminfo.a

$(SVCINFO): $(SVCINFO_OBJS) \
		$(BUILD_DIR)/lib/libewoksys.a \
		$(BUILD_DIR)/lib/libcurses.a \
		$(BUILD_DIR)/lib/libterminfo.a
	$(LD) -Ttext=100 $(SVCINFO_OBJS) -o $(SVCINFO) $(LDFLAGS) -lcurses -lterminfo $(EWOK_LIBC)

clean:
	rm -f $(SVCINFO_OBJS)

