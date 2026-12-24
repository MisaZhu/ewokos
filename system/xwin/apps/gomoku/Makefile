SYS_DIR = ../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

.DEFAULT_GOAL := all
BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
APP_DIR = $(BUILD_DIR)/rootfs/apps/gomoku
TARGET = $(APP_DIR)/gomoku
CFLAGS += -I $(BUILD_DIR)/include

.PHONY: all clean
all: $(TARGET) res/App.tsx res/engine.ts res/icon.png
	mkdir -p $(APP_DIR)/res
	cp res/*.tsx res/*.ts res/icon.png $(APP_DIR)/res/

$(TARGET): $(ARCH)/launcher.o $(BUILD_DIR)/lib/libewoksys.a $(BUILD_DIR)/lib/libc.a $(BUILD_DIR)/lib/libgloss.a $(BUILD_DIR)/lib/libopenlibm.a
	$(LD) -Ttext=100 $< -o $@ -L $(BUILD_DIR)/lib $(EWOK_LIBC)

clean:
	rm -f $(ARCH)/launcher.o
	rm -fr $(APP_DIR)
