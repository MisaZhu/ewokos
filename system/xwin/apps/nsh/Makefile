SYS_DIR = ../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
APP_DIR = $(BUILD_DIR)/rootfs/apps/nsh
CFLAGS += -I $(BUILD_DIR)/include
RUSTC ?= rustc
RUST_LIB = $(ARCH)/libnsh.a

.PHONY: all clean
all: $(APP_DIR)/nsh $(APP_DIR)/res/icon.png

$(RUST_LIB): rust/lib.rs Makefile
	@mkdir -p $(dir $@)
	$(RUSTC) --edition 2024 --target aarch64-unknown-none --crate-type staticlib \
		-C panic=abort -C opt-level=s -C lto=fat --crate-name nsh --out-dir $(ARCH) --emit=link,dep-info $<

$(APP_DIR)/nsh: $(ARCH)/main.o $(RUST_LIB) $(BUILD_DIR)/lib/libx.a \
		$(BUILD_DIR)/lib/libgraph.a $(BUILD_DIR)/lib/libfont.a $(BUILD_DIR)/lib/libewoksys.a
	$(LD) -Ttext=100 $(ARCH)/main.o $(RUST_LIB) -o $@ -L $(BUILD_DIR)/lib \
		$(EWOK_LIB_X) $(EWOK_LIB_GRAPH) $(EWOK_LIBC)

$(APP_DIR)/res/icon.png: res/icon.png
	@mkdir -p $(dir $@)
	cp $< $@

clean:
	rm -f $(ARCH)/main.o $(ARCH)/main.d $(RUST_LIB) $(ARCH)/nsh.d
	rm -rf $(APP_DIR)
