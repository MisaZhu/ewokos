SYS_DIR = ../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

.DEFAULT_GOAL := all
BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
APP_DIR = $(BUILD_DIR)/rootfs/apps/activity
TARGET = $(APP_DIR)/activity
SOURCES = $(wildcard res/*.ts res/*.tsx)
CFLAGS += -I $(BUILD_DIR)/include

.PHONY: all clean
all: $(TARGET) res/App.tsx $(SOURCES) res/icon.png
	mkdir -p $(APP_DIR)/res
	cp $(SOURCES) res/icon.png $(APP_DIR)/res/

$(TARGET): $(ARCH)/launcher.o $(BUILD_DIR)/lib/libewoksys.a $(BUILD_DIR)/lib/libc.a $(BUILD_DIR)/lib/libgloss.a $(BUILD_DIR)/lib/libopenlibm.a
	mkdir -p $(APP_DIR)
	$(LD) -Ttext=100 $< -o $@ -L $(BUILD_DIR)/lib $(EWOK_LIBC)

clean:
	rm -f $(ARCH)/launcher.o
	rm -fr $(APP_DIR)
