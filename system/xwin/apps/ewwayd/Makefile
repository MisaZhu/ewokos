SYS_DIR=../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule
BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
CFLAGS += -I$(SYS_DIR)/gui/libs/font/include -I$(BUILD_DIR)/include
ifeq ($(HW),virt)
CFLAGS += -DEWWAYD_VIRTIO_MOUSE
endif
ifeq ($(EW_P10_NEON),yes)
CFLAGS += -DEW_P10_NEON
endif
ifeq ($(EW_P5_TRACE),yes)
CFLAGS += -DEW_P5_TRACE
endif
ifeq ($(EW_P7_INJECT),yes)
CFLAGS += -DEW_P7_INJECT
endif
ifeq ($(EW_P5_FULL),yes)
CFLAGS += -DEW_P5_FULL
endif
TASK = $(BUILD_DIR)/rootfs/apps/ewwayd/ewwayd
OBJS = $(ARCH)/plugins.o $(ARCH)/plugin-assets.o $(ARCH)/theme.o $(ARCH)/resident.o $(ARCH)/lock.o $(ARCH)/panel.o $(ARCH)/services.o $(ARCH)/server.o $(ARCH)/wm.o $(ARCH)/layout.o $(ARCH)/client.o $(ARCH)/input.o $(ARCH)/touch.o $(ARCH)/scene.o
OBJS += $(ARCH)/native.o $(ARCH)/popup.o $(ARCH)/selection.o $(ARCH)/desktop.o $(ARCH)/shell.o $(ARCH)/apps.o $(ARCH)/session.o
ifeq ($(WAYLAND_GK_NATIVE),yes)
ifeq ($(WAYLAND_LEGACY),yes)
$(error WAYLAND_GK_NATIVE requires the current memfd/SCM_RIGHTS SDK)
endif
CFLAGS += -DEWWAYD_GK_NATIVE
# A full board root uses the normal /apps paths and /etc selectors.
# Preserve the independent user-directory trial builds by default.
ifeq ($(WAYLAND_GK_SYSTEM),yes)
CFLAGS += -DEWWAYD_GK_SYSTEM
endif
OBJS := $(patsubst $(ARCH)/%.o,$(ARCH)/gk-native/%.o,$(OBJS))
TASK = $(ARCH)/gk-native/ewwayd
$(ARCH)/gk-native/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@
$(ARCH)/gk-native/client.o $(ARCH)/gk-native/apps.o: apps.h
$(ARCH)/gk-native/shell.o: ../xapps/Pinyin.inc
$(ARCH)/gk-native/native.o: gk-input.h
.DEFAULT_GOAL := all
endif
# Isolate object files and the output. A legacy build must never replace the
# default compositor in a staged Wayland image.
ifeq ($(WAYLAND_LEGACY),yes)
CFLAGS += -DEWWAYD_LEGACY
ifndef LEGACY_LIB_DIR
$(error WAYLAND_LEGACY=yes requires LEGACY_LIB_DIR pointing at the matching old SDK lib directory)
endif
$(ARCH)/legacy/ewwayd: $(addprefix $(LEGACY_LIB_DIR)/,libsocket.a libx.a libgraph.a libewoksys.a libgloss.a)
OBJS := $(patsubst $(ARCH)/%.o,$(ARCH)/legacy/%.o,$(filter-out $(ARCH)/native.o,$(OBJS)))
TASK = $(ARCH)/legacy/ewwayd
$(ARCH)/legacy/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@
$(ARCH)/legacy/client.o $(ARCH)/legacy/apps.o: apps.h
$(ARCH)/legacy/shell.o: ../xapps/Pinyin.inc
.DEFAULT_GOAL := all
endif
CTL = $(BUILD_DIR)/rootfs/bin/ewctl
CTL_OBJ = $(ARCH)/ewctl.o
ifeq ($(WAYLAND_GK_NATIVE),yes)
CTL = $(ARCH)/gk-native/ewctl
CTL_OBJ = $(ARCH)/gk-native/ewctl.o
endif
SESSION = $(BUILD_DIR)/rootfs/bin/wlsession
all: $(TASK) $(if $(filter yes,$(WAYLAND_LEGACY)),,$(CTL)) $(if $(filter yes,$(WAYLAND_LEGACY) $(WAYLAND_GK_NATIVE)),,$(SESSION))

$(CTL_OBJ) $(OBJS): theme.h theme-ink.h
$(CTL_OBJ): shortcuts.h p17.h desktop-client.h desktop-api.h app-registry.h wire.h
$(CTL): $(CTL_OBJ) $(addprefix $(BUILD_DIR)/lib/,libsocket.a libewoksys.a libgloss.a)
	$(LD) -Ttext=100 $< -o $@ -L$(BUILD_DIR)/lib -lsocket $(EWOK_LIBC)

$(SESSION): $(ARCH)/wlsession.o $(addprefix $(BUILD_DIR)/lib/,libewoksys.a libgloss.a)
	$(LD) -Ttext=100 $(ARCH)/wlsession.o -o $@ -L$(BUILD_DIR)/lib $(EWOK_LIBC)

# A changed compiler option must invalidate objects even on a shared SDK.
CONFIG_STAMP := $(dir $(firstword $(OBJS)))ewwayd.flags
CONFIG_VALUE := v2 $(CC) $(CFLAGS) $(BUILD_DIR) $(LEGACY_LIB_DIR)
# GNU make 3.81 truncates mtimes to whole seconds. Explicitly force both
# compile and link for same-second switches, including a return to old flags.
ifeq ($(shell printf '%s\n' '$(CONFIG_VALUE)' | cmp -s - $(CONFIG_STAMP) && echo same),)
.PHONY: check-ewwayd-flags
check-ewwayd-flags:
	@rm -f $(CONFIG_STAMP)
$(OBJS) $(TASK): check-ewwayd-flags
endif

$(OBJS): feedback.inc shell-icons.h recovery.inc $(wildcard snapshot-cache.h) plugins.h $(wildcard plugin-assets.h) capture.h capture.inc capture-png.h $(wildcard tools.inc productivity.h tool-grid.h) p17.h modes.inc $(wildcard shortcuts.h shortcuts.inc touch-menu.inc) resident-api.h resident.h $(wildcard resident-policy.inc launcher-files.inc) app-layout.h split.h desktop-api.h app-registry.h chrome.h dpi.h dpi-prefs.h typography.h $(wildcard $(SYS_DIR)/gui/libs/font/include/font/wl_fonts.h) blend.h lock.h panel.h prefs.h services.h touch.h scale.h gk-input.h wm.h wire.h server.h state.h native.h shell.h session-query.h $(wildcard damage.h)
$(ARCH)/client.o $(ARCH)/apps.o: apps.h
$(ARCH)/shell.o: ../xapps/Pinyin.inc

$(TASK): $(OBJS) $(addprefix $(BUILD_DIR)/lib/,libsocket.a libx.a libgraph.a libewoksys.a libgloss.a)
	$(LD) -Ttext=100 $(OBJS) -o $@ -L$(if $(filter yes,$(WAYLAND_LEGACY)),$(LEGACY_LIB_DIR),$(BUILD_DIR)/lib) -lsocket $(EWOK_LIB_X) $(EWOK_LIB_GRAPH) $(EWOK_LIBC)

	@printf '%s\n' '$(CONFIG_VALUE)' > $(CONFIG_STAMP).tmp
	@mv -f $(CONFIG_STAMP).tmp $(CONFIG_STAMP)

clean:
	rm -f $(OBJS) $(if $(filter yes,$(WAYLAND_LEGACY)),,$(CTL) $(CTL_OBJ)) $(CONFIG_STAMP) $(TASK) $(ARCH)/wlblit $(ARCH)/wlblit.o $(if $(filter yes,$(WAYLAND_LEGACY) $(WAYLAND_GK_NATIVE)),,$(ARCH)/wlsession.o $(SESSION))

# Independent synthetic trial. Never install or run at session startup.
.PHONY: p10-blit
p10-blit: $(ARCH)/wlblit.o
	$(LD) -Ttext=100 $< -o $(ARCH)/wlblit -L$(BUILD_DIR)/lib -lg2dclient $(EWOK_LIBC)

$(ARCH)/shell.o $(ARCH)/legacy/shell.o $(ARCH)/gk-native/shell.o: settings.inc settings-storage.inc settings-api.h
