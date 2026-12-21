SYS_DIR=../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
TARGET_DIR = $(BUILD_DIR)/rootfs

LDFLAGS = -L $(BUILD_DIR)/lib

CXXFLAGS += -I. -I $(BUILD_DIR)/include

XWM_OBJS = $(ARCH)/xwm.o $(ARCH)/OpenCDEWM.o

XWM_NAME = opencde
XWM = $(TARGET_DIR)/sbin/x/xwm/$(XWM_NAME)
XWM_THEME_DIR = $(TARGET_DIR)/usr/x/xwm/$(XWM_NAME)

all: $(XWM) theme_install

#the WM's theme pack (theme.json + cursors) ships with the project and is
#installed under /usr/x/xwm/<name>, where xserverd and setup read it
theme_install:
	@mkdir -p $(XWM_THEME_DIR)
	@cp -Rp theme/. $(XWM_THEME_DIR)/

$(XWM): $(XWM_OBJS) \
		$(BUILD_DIR)/lib/libewoksys.a  \
		$(BUILD_DIR)/lib/libx++.a \
		$(BUILD_DIR)/lib/libx.a \
		$(BUILD_DIR)/lib/libfont.a \
		$(BUILD_DIR)/lib/libgraph.a \
		$(BUILD_DIR)/lib/libcxx.a \
		$(BUILD_DIR)/lib/libewokstl.a \
		$(BUILD_DIR)/lib/libwidget++.a
	$(LD) -Ttext=100 $(XWM_OBJS) -o $(XWM) $(LDFLAGS) $(EWOK_LIB_X) $(EWOK_LIB_GRAPH) $(EWOK_LIBC) -lcxx

clean:
	rm -f $(XWM_OBJS)
