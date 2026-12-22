ARCH ?= aarch64
HW ?= virt
INPUT ?= Counter.tsx
SYS_DIR = ../../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

.DEFAULT_GOAL := all
BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
TARGET = $(BUILD_DIR)/rootfs/apps/nsh-native/nsh-native
CXXFLAGS += -I $(BUILD_DIR)/include

.PHONY: all watch clean generate
all: $(TARGET)

# INPUT may switch between files even if the new source is older.
generate:
	node compile.js "$(INPUT)" ui.h

watch:
	node compile.js "$(INPUT)" ui.h --watch

$(ARCH)/main.o: generate ui_model.h
$(TARGET): $(ARCH)/main.o $(wildcard $(BUILD_DIR)/lib/*.a)
	$(LD) -Ttext=100 $< -o $@ -L $(BUILD_DIR)/lib $(EWOK_LIB_X) $(EWOK_LIB_GRAPH) $(EWOK_LIBC) -lcxx

clean:
	rm -f $(ARCH)/main.o $(ARCH)/main.d ui.h ui.h.ui $(TARGET)
