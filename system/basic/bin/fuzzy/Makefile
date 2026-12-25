SYS_DIR=../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

.DEFAULT_GOAL := all
BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
BIN = $(BUILD_DIR)/rootfs/bin
CFLAGS += -I $(BUILD_DIR)/include

all: $(BIN)/ff $(BIN)/fzf
$(ARCH)/ff.o: picker.h
$(BIN)/ff: $(ARCH)/ff.o $(BUILD_DIR)/lib/libewoksys.a
	$(LD) -Ttext=100 $< -o $@ -L $(BUILD_DIR)/lib $(EWOK_LIBC)

$(BIN)/fzf: $(BIN)/ff
	cp $< $@

clean:
	rm -f $(ARCH)/ff.o
