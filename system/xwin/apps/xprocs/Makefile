SYS_DIR=../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

.DEFAULT_GOAL := all

BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
TARGET_DIR = $(BUILD_DIR)/rootfs

LDFLAGS = -L $(BUILD_DIR)/lib

CFLAGS += -I $(BUILD_DIR)/include
CXXFLAGS += -I $(BUILD_DIR)/include

XPROCS_OBJS = $(ARCH)/xprocs.o
LD_LIB_DEPS = \
	$(BUILD_DIR)/lib/libwidget++.a \
	$(BUILD_DIR)/lib/libx++.a \
	$(BUILD_DIR)/lib/libx.a \
	$(BUILD_DIR)/lib/libtinyjson.a \
	$(BUILD_DIR)/lib/libewokstl.a \
	$(BUILD_DIR)/lib/libsocket.a \
	$(BUILD_DIR)/lib/libfont.a \
	$(BUILD_DIR)/lib/libfreetype.a \
	$(BUILD_DIR)/lib/libiconbuf.a \
	$(BUILD_DIR)/lib/libgraph.a \
	$(BUILD_DIR)/lib/libpng.a \
	$(BUILD_DIR)/lib/libjpeg.a \
	$(BUILD_DIR)/lib/libgif.a \
	$(BUILD_DIR)/lib/libtga.a \
	$(BUILD_DIR)/lib/libsvg.a \
	$(BUILD_DIR)/lib/libz.a \
	$(BUILD_DIR)/lib/libdisplayman.a \
	$(BUILD_DIR)/lib/libdisplay.a \
	$(BUILD_DIR)/lib/libkeyb.a \
	$(BUILD_DIR)/lib/libmouse.a \
	$(BUILD_DIR)/lib/libewoksys.a \
	$(BUILD_DIR)/lib/libc.a \
	$(BUILD_DIR)/lib/libgloss.a \
	$(BUILD_DIR)/lib/libcxx.a

XPROCS_DIR = $(TARGET_DIR)/apps/xprocs
XPROCS = $(XPROCS_DIR)/xprocs

# Keep the two link products separate. Always install the selected entry,
# including when toggling NSH without clean and both products are current.
CLASSIC = $(BUILD_DIR)/xprocs-classic
LAUNCHER = $(BUILD_DIR)/xprocs-launcher
.PHONY: all clean
ifeq ($(NSH),yes)
all: $(CLASSIC) $(LAUNCHER) res/App.tsx res/icon.png
	mkdir -p $(XPROCS_DIR)/res
	cp res/App.tsx res/icon.png $(XPROCS_DIR)/res/
	cp $(CLASSIC) $(XPROCS)-classic
	cp $(LAUNCHER) $(XPROCS)
else
all: $(CLASSIC) res/icon.png
	mkdir -p $(XPROCS_DIR)/res
	cp res/icon.png $(XPROCS_DIR)/res/
	cp $(CLASSIC) $(XPROCS)
	rm -f $(XPROCS)-classic $(XPROCS_DIR)/res/App.tsx
endif

$(CLASSIC): $(XPROCS_OBJS) $(LD_LIB_DEPS)
	$(LD) -Ttext=100 $(XPROCS_OBJS) -o $@ $(LDFLAGS) $(EWOK_LIB_X) $(EWOK_LIB_GRAPH) $(EWOK_LIBC) -lcxx

$(LAUNCHER): $(ARCH)/launcher.o $(BUILD_DIR)/lib/libewoksys.a $(BUILD_DIR)/lib/libc.a $(BUILD_DIR)/lib/libgloss.a
	$(LD) -Ttext=100 $< -o $@ $(LDFLAGS) $(EWOK_LIBC)

clean:
	rm -f $(XPROCS_OBJS) $(ARCH)/launcher.o $(CLASSIC) $(LAUNCHER)
	rm -fr $(XPROCS_DIR)
