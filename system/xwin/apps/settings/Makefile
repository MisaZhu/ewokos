SYS_DIR = ../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

.DEFAULT_GOAL := all
BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
APP_DIR = $(BUILD_DIR)/rootfs/apps/settings
TARGET = $(APP_DIR)/settings
OBJS = $(patsubst %.cc,$(ARCH)/%.o,$(wildcard *.cc))
CXXFLAGS += -I $(BUILD_DIR)/include $(SETTINGS_FLAGS)
LIBS = $(EWOK_LIB_X) $(EWOK_LIB_GRAPH) $(EWOK_LIBC) -lcxx

.PHONY: all clean
all: $(TARGET) res/icon.png
	mkdir -p $(APP_DIR)/res
	cp res/icon.png $(APP_DIR)/res/

$(TARGET): $(OBJS) $(BUILD_DIR)/lib/libwidget++.a $(BUILD_DIR)/lib/libx++.a \
		$(BUILD_DIR)/lib/libx.a $(BUILD_DIR)/lib/libgraph.a $(BUILD_DIR)/lib/libfont.a \
		$(BUILD_DIR)/lib/libtinyjson.a $(BUILD_DIR)/lib/libewokstl.a $(BUILD_DIR)/lib/libewoksys.a \
		$(BUILD_DIR)/lib/libc.a $(BUILD_DIR)/lib/libcxx.a
	mkdir -p $(APP_DIR)
	$(LD) -Ttext=100 $(OBJS) -o $@ -L $(BUILD_DIR)/lib $(LIBS)

clean:
	rm -f $(OBJS) $(OBJS:.o=.d)
	rm -fr $(APP_DIR)
