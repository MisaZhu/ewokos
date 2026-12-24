SYS_DIR=../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

.DEFAULT_GOAL := all

BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
TARGET_DIR = $(BUILD_DIR)/rootfs

LDFLAGS = -L $(BUILD_DIR)/lib

CXXFLAGS += -I $(BUILD_DIR)/include

TETRIS_OBJS = $(ARCH)/tetris.o
LD_LIB_DEPS = \
	$(BUILD_DIR)/lib/libwidget++.a \
	$(BUILD_DIR)/lib/libx++.a \
	$(BUILD_DIR)/lib/libx.a \
	$(BUILD_DIR)/lib/libtinyjson.a \
	$(BUILD_DIR)/lib/libewokstl.a \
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
	$(BUILD_DIR)/lib/libopenlibm.a \
	$(BUILD_DIR)/lib/libdisplayman.a \
	$(BUILD_DIR)/lib/libdisplay.a \
	$(BUILD_DIR)/lib/libkeyb.a \
	$(BUILD_DIR)/lib/libmouse.a \
	$(BUILD_DIR)/lib/libewoksys.a \
	$(BUILD_DIR)/lib/libc.a \
	$(BUILD_DIR)/lib/libgloss.a \
	$(BUILD_DIR)/lib/libcxx.a

TETRIS_DIR = $(TARGET_DIR)/apps/tetris
TETRIS = $(TETRIS_DIR)/tetris

all: $(TETRIS_DIR) $(TETRIS)

$(TETRIS): $(TETRIS_OBJS) $(LD_LIB_DEPS)
	$(LD) -Ttext=100 $(TETRIS_OBJS) -o $(TETRIS) $(LDFLAGS) $(EWOK_LIB_X) $(EWOK_LIB_GRAPH) $(EWOK_LIBC) -lcxx

$(TETRIS_DIR):
	mkdir -p $(TETRIS_DIR)
	cp -r res $(TETRIS_DIR)

clean:
	rm -f $(TETRIS_OBJS)
	rm -fr $(TETRIS_DIR)
