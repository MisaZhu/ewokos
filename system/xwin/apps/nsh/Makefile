SYS_DIR = ../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
APP_DIR = $(BUILD_DIR)/rootfs/apps/nsh
CFLAGS += -I $(BUILD_DIR)/include
.DEFAULT_GOAL := all
include qjs/quickjs.mk
include taffy.mk
OBJS = $(ARCH)/video.o $(ARCH)/main.o $(ARCH)/bridge.o $(QJS_OBJS)
OBJS += $(ARCH)/widgets.o
$(ARCH)/widgets.o: CXXFLAGS += -I$(BUILD_DIR)/include -Iqjs
OBJS += $(ARCH)/settings.o $(ARCH)/process.o $(ARCH)/desktop.o $(ARCH)/standard.o $(ARCH)/sound.o
$(ARCH)/main.o $(ARCH)/bridge.o $(ARCH)/desktop.o $(ARCH)/widgets.o: nsh.h
$(ARCH)/widgets.o: wayland.h
$(ARCH)/standard.o: CFLAGS += -I$(BUILD_DIR)/include/wolfssl -DWOLFSSL_USER_SETTINGS
RES = media.js flower.mp4 LICENSE-FFMPEG MEDIA.md api.js base.js icon.png compiler.js runtime.js App.tsx App.test.tsx Keyboard.tsx

OBJS += $(ARCH)/shader.o $(ARCH)/shader_cpu.o
RES += shader.js desktop.js
include webview.mk
$(ARCH)/shaders.inc: compiler/shaders.py res/gallery/demos/Shaders.tsx
	@mkdir -p $(dir $@)
	python3 $< > $@.tmp && mv $@.tmp $@
$(ARCH)/shader_cpu.o: CXXFLAGS += -I$(ARCH) -I$(BUILD_DIR)/include -fno-math-errno
$(ARCH)/shader_cpu.o: $(ARCH)/shaders.inc

RUST_NOTICES = $(addprefix $(APP_DIR)/res/,LICENSE-APACHE LICENSE-TAFFY DEPENDENCY-LICENSES)

.PHONY: all clean
.PHONY: gallery
gallery:
	@mkdir -p $(APP_DIR)/res
	cp -R res/gallery res/nsh-gallery-ui $(APP_DIR)/res/

all: resources $(APP_DIR)/nsh
ifeq ($(WAYLAND)$(NSH),yesyes)
all: wayland
endif

.PHONY: resources
resources: gallery $(RUST_NOTICES) $(APP_DIR)/res/LICENSES.txt $(APP_DIR)/res/LICENSE-QUICKJS $(addprefix $(APP_DIR)/res/,$(RES))

# Use the EwokOS projects submodule's cross-configured FFmpeg SDK.
FFMPEG_STAMP = $(BUILD_DIR)/lib/.ffmpeg-libs-$(HW)-$(ARCH)
$(FFMPEG_STAMP):
	$(MAKE) -C $(SYS_DIR)/../projects/video/libs/ffmpeg/lib -f ewok.mk ARCH=$(ARCH) HW=$(HW) ewokos=$(abspath $(SYS_DIR)/..)
$(ARCH)/video.o: $(FFMPEG_STAMP)
$(APP_DIR)/nsh: $(OBJS) $(RUST_LIB) $(BUILD_DIR)/lib/libwidget++.a $(BUILD_DIR)/lib/libx++.a $(BUILD_DIR)/lib/libx.a \
		$(BUILD_DIR)/lib/libgraph.a $(BUILD_DIR)/lib/libfont.a $(BUILD_DIR)/lib/libewoksys.a
	$(LD) -Ttext=100 $(OBJS) $(RUST_LIB) -o $@ -L $(BUILD_DIR)/lib \
		-lavformat -lavcodec -lswscale -lswresample --whole-archive -lavutil --no-whole-archive $(EWOK_LIB_X) $(WEB_LIBS) $(EWOK_LIB_GRAPH) -lz -lwolfssl -lsocket -lopenlibm $(EWOK_LIBC) -lcxx $(shell $(CC) -print-libgcc-file-name)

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

resources: $(APP_DIR)/res/plot.js $(APP_DIR)/res/terminal.js
resources: $(APP_DIR)/res/standard.js $(APP_DIR)/res/standard-web.js $(APP_DIR)/res/LICENSE-STANDARD

clean:
	rm -f $(ARCH)/wlmain.o $(ARCH)/wayland.o $(ARCH)/wlmain.d $(ARCH)/wayland.d $(ARCH)/shaders.inc $(OBJS) $(OBJS:.o=.d)
	rm -rf $(NSH_CARGO_DIR) $(APP_DIR)

# An independent executable. Share QuickJS, Taffy and the software widget
# renderer with nsh, but use Wayland for all window and input operations.
WL_OBJS = $(filter-out $(ARCH)/main.o $(ARCH)/desktop.o,$(OBJS)) $(ARCH)/wlmain.o $(ARCH)/wayland.o
$(ARCH)/wlmain.o: main.c nsh.h wayland.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -DNSH_WAYLAND -c $< -o $@
$(ARCH)/wayland.o: wayland.h nsh.h frame_clock.h frame_scheduler.h $(BUILD_DIR)/include/ewwl.h
.PHONY: wayland
wayland: resources $(APP_DIR)/wlnsh
$(APP_DIR)/wlnsh: $(WL_OBJS) $(RUST_LIB) $(BUILD_DIR)/lib/libewwl.a $(BUILD_DIR)/lib/libsocket.a $(BUILD_DIR)/lib/libewoksys.a $(BUILD_DIR)/lib/libc.a $(BUILD_DIR)/lib/libgloss.a
	$(LD) -Ttext=100 $(WL_OBJS) $(RUST_LIB) -o $@ -L $(BUILD_DIR)/lib \
		-lavformat -lavcodec -lswscale -lswresample --whole-archive -lavutil --no-whole-archive $(EWOK_LIB_X) $(WEB_LIBS) $(EWOK_LIB_GRAPH) -lz -lwolfssl -lewwl -lsocket -lopenlibm $(EWOK_LIBC) -lcxx $(shell $(CC) -print-libgcc-file-name)
