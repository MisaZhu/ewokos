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
$(ARCH)/widgets.o: native-terminal.inc ../../libs/widget++/include/Widget/TerminalGrid.h
$(ARCH)/widgets.o: wayland.h native-surface.inc ../../libs/widget++/include/Widget/NativeSurface.h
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
	rm -f $(ARCH)/foot-main.o $(ARCH)/foot-main.d $(ARCH)/foot-widgets.o $(ARCH)/foot-widgets.d $(FOOT) $(FOOT_LICENSE)
	rm -f $(ARCH)/resident.o $(ARCH)/resident.d $(ARCH)/resident.inc* $(ARCH)/wltrace.cfg* $(ARCH)/wlbridge.d $(ARCH)/wlcache.d $(ARCH)/wlbridge.o $(ARCH)/wlcache.o $(ARCH)/wlcache*.inc $(ARCH)/wlmain.o $(ARCH)/wayland.o $(ARCH)/wlmain.d $(ARCH)/wayland.d $(ARCH)/shaders.inc $(OBJS) $(OBJS:.o=.d)
	rm -rf $(NSH_CARGO_DIR) $(APP_DIR)

# An independent executable. Share QuickJS, Taffy and the software widget
# renderer with nsh, but use Wayland for all window and input operations.
WL_OBJS = $(filter-out $(ARCH)/main.o $(ARCH)/desktop.o $(ARCH)/bridge.o,$(OBJS)) \
    $(ARCH)/wlmain.o $(ARCH)/wayland.o $(ARCH)/wlbridge.o $(ARCH)/wlcache.o $(ARCH)/resident.o
$(ARCH)/resident.inc: compiler/resident.cjs res/resident.tsx res/compiler.js
	@mkdir -p $(dir $@)
	$(NODE) $< > $@.tmp && mv $@.tmp $@
$(ARCH)/resident.o: CFLAGS += -I$(ARCH)
$(ARCH)/resident.o: $(ARCH)/resident.inc ../ewwayd/resident-api.h ../ewwayd/resident-client.h ../ewwayd/app-registry.h ../ewwayd/services.h ../ewwayd/desktop-api.h
ifeq ($(EW_P5_TRACE),yes)
$(ARCH)/wayland.o $(ARCH)/wlbridge.o $(ARCH)/wlcache.o: CFLAGS += -DEW_P5_TRACE
endif
# Keep XWin objects independent of the Wayland trace and cache settings.
NODE ?= node
WL_TS = $(shell find res ../activity/res ../gomoku/res ../settings/res ../xprocs/res -name '*.ts' -o -name '*.tsx')
WL_OBJS += $(patsubst %.c,$(ARCH)/%.o,$(wildcard p11_*.c))
$(ARCH)/wlmain.o $(ARCH)/wlbridge.o $(ARCH)/wayland.o $(ARCH)/wlcache.o: p11.h ../ewwayd/theme.h dpi.h ../ewwayd/dpi.h ../ewwayd/dpi-prefs.h ../ewwayd/session-query.h ../ewwayd/theme-ink.h
$(ARCH)/wlmain.o: ../ewwayd/app-registry.h p27-thumbnail.inc
$(ARCH)/p11_desktop.o: ../ewwayd/app-registry.h ../ewwayd/desktop-api.h ../ewwayd/desktop-client.h ../ewwayd/session-query.h
$(ARCH)/p11_daily.o: daily-pty.inc daily-pty-slave.inc ../ewwayd/theme.h ../ewwayd/desktop-client.h ../ewwayd/desktop-api.h dpi.h ../ewwayd/dpi.h ../ewwayd/dpi-prefs.h ../ewwayd/theme-ink.h
$(ARCH)/wlcache.inc: res/compiler.js res/runtime.js res/desktop.js compiler/precompile.cjs $(WL_TS)
	@mkdir -p $(dir $@)
	$(NODE) compiler/precompile.cjs > $@.tmp && mv $@.tmp $@
$(ARCH)/wlcache.o: CFLAGS += -I$(ARCH) -I$(BUILD_DIR)/include/wolfssl -DWOLFSSL_USER_SETTINGS
$(ARCH)/wlcache.o: $(ARCH)/wlcache.inc wayland.h
$(ARCH)/wlbridge.o: bridge.c nsh.h wayland.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -DNSH_WAYLAND -c $< -o $@
$(ARCH)/wlmain.o: main.c nsh.h wayland.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -DNSH_WAYLAND -c $< -o $@
$(ARCH)/wayland.o: wayland.h nsh.h frame_clock.h frame_scheduler.h $(BUILD_DIR)/include/ewwl.h
# Foot uses its own entry point and VT backend. Never switch compiler flags
# on the existing NSH objects: both executables must coexist in the image.
FOOT = $(BUILD_DIR)/rootfs/bin/foot
FOOT_LICENSE = $(BUILD_DIR)/rootfs/apps/foot/LICENSE
FOOT_OBJS = $(filter-out $(ARCH)/widgets.o $(ARCH)/wlmain.o,$(WL_OBJS)) $(ARCH)/foot-main.o $(ARCH)/foot-widgets.o
$(ARCH)/foot-main.o: main.c nsh.h wayland.h p11.h dpi.h ../ewwayd/app-registry.h p27-thumbnail.inc
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -DNSH_WAYLAND -DEW_FOOT -c $< -o $@
$(ARCH)/foot-widgets.o: widgets.cpp native-terminal.inc native-surface.inc nsh.h wayland.h \
		../foot/FootGrid.h ../foot/vt.inc ../foot/foot_config.h ../../libs/widget++/include/Widget/TerminalGrid.h
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -I$(BUILD_DIR)/include -Iqjs -DEW_FOOT -c $< -o $@
$(FOOT_LICENSE): ../foot/LICENSE
	@mkdir -p $(dir $@)
	cp $< $@

.PHONY: wayland
wayland: resources $(APP_DIR)/wlnsh $(FOOT) $(FOOT_LICENSE)
	@mkdir -p $(APP_DIR)/res
	cp -R res/p11 $(APP_DIR)/res/
$(APP_DIR)/wlnsh: $(WL_OBJS)
$(FOOT): $(FOOT_OBJS)
$(FOOT) $(APP_DIR)/wlnsh: $(RUST_LIB) $(BUILD_DIR)/lib/libewwl.a $(BUILD_DIR)/lib/libsocket.a $(BUILD_DIR)/lib/libewoksys.a $(BUILD_DIR)/lib/libc.a $(BUILD_DIR)/lib/libgloss.a
	@mkdir -p $(dir $@)
	$(LD) -Ttext=100 $(if $(filter $(FOOT),$@),$(FOOT_OBJS),$(WL_OBJS)) $(RUST_LIB) -o $@ -L $(BUILD_DIR)/lib \
		-lavformat -lavcodec -lswscale -lswresample --whole-archive -lavutil --no-whole-archive $(EWOK_LIB_X) $(WEB_LIBS) $(EWOK_LIB_GRAPH) -lz -lwolfssl -lewwl -ltinyjson -lsocket -lopenlibm $(EWOK_LIBC) -lcxx $(shell $(CC) -print-libgcc-file-name)

# GNU Make 3.81 compares whole seconds. Force recompilation and relinking
# on a mode change even if it happens in the same second as the last build.
ifeq ($(WAYLAND_GK_SYSTEM),yes)
$(ARCH)/p11_daily.o: CFLAGS += -DEW_GK_PTY_SHELL
endif
P5_MODE = trace=$(EW_P5_TRACE) gk_system=$(WAYLAND_GK_SYSTEM)
P5_CONFIG = $(ARCH)/wltrace.cfg
ifneq ($(shell cat $(P5_CONFIG) 2>/dev/null),$(P5_MODE))
.PHONY: changed-p5-mode
$(ARCH)/wayland.o $(ARCH)/wlcache.o $(ARCH)/wlbridge.o $(ARCH)/p11_daily.o $(APP_DIR)/wlnsh $(FOOT): changed-p5-mode
changed-p5-mode:
	@mkdir -p $(ARCH)
	@echo "$(P5_MODE)" > $(P5_CONFIG)
endif

$(ARCH)/p11_daily.o: p28-notes.inc p27-files.inc p27-files-js.inc p25-settings.inc ../ewwayd/settings-api.h ../ewwayd/shortcuts.h ../ewwayd/app-registry.h $(BUILD_DIR)/include/ewwl.h
