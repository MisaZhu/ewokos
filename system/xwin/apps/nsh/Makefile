SYS_DIR = ../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
APP_DIR = $(BUILD_DIR)/rootfs/apps/nsh
CFLAGS += -I $(BUILD_DIR)/include
.DEFAULT_GOAL := all
include qjs/quickjs.mk
include taffy.mk
OBJS = $(ARCH)/main.o $(ARCH)/bridge.o $(QJS_OBJS)
OBJS += $(ARCH)/standard.o
$(ARCH)/standard.o: CFLAGS += -I$(BUILD_DIR)/include/wolfssl -DWOLFSSL_USER_SETTINGS
RES = api.js base.js icon.png compiler.js runtime.js App.tsx App.test.tsx Keyboard.tsx

RUST_NOTICES = $(addprefix $(APP_DIR)/res/,LICENSE-APACHE LICENSE-TAFFY DEPENDENCY-LICENSES)

.PHONY: all clean
.PHONY: gallery
gallery:
	@mkdir -p $(APP_DIR)/res
	cp -R res/gallery res/nsh-gallery-ui $(APP_DIR)/res/

all: gallery $(RUST_NOTICES) $(APP_DIR)/nsh $(APP_DIR)/res/LICENSES.txt $(APP_DIR)/res/LICENSE-QUICKJS $(addprefix $(APP_DIR)/res/,$(RES))

$(APP_DIR)/nsh: $(OBJS) $(RUST_LIB) $(BUILD_DIR)/lib/libx.a \
		$(BUILD_DIR)/lib/libgraph.a $(BUILD_DIR)/lib/libfont.a $(BUILD_DIR)/lib/libewoksys.a
	$(LD) -Ttext=100 $(OBJS) $(RUST_LIB) -o $@ -L $(BUILD_DIR)/lib \
		$(EWOK_LIB_X) $(EWOK_LIB_GRAPH) -lz -lwolfssl -lsocket -lopenlibm $(EWOK_LIBC)

$(RUST_NOTICES): $(APP_DIR)/res/%: rust/%
	@mkdir -p $(dir $@)
	cp $< $@

$(APP_DIR)/res/LICENSES.txt: compiler/LICENSES.txt
	@mkdir -p $(dir $@)
	cp $< $@

$(APP_DIR)/res/LICENSE-QUICKJS: qjs/LICENSE
	@mkdir -p $(dir $@)
	cp $< $@

$(APP_DIR)/res/%: res/%
	@mkdir -p $(dir $@)
	cp $< $@

all: $(APP_DIR)/res/plot.js $(APP_DIR)/res/terminal.js
all: $(APP_DIR)/res/standard.js

clean:
	rm -f $(OBJS) $(OBJS:.o=.d)
	rm -rf $(NSH_CARGO_DIR) $(APP_DIR)
