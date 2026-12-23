SYS_DIR=../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule
BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
CFLAGS += -I$(BUILD_DIR)/include
TASK = $(BUILD_DIR)/rootfs/apps/ewwayd/ewwayd
OBJS = $(ARCH)/server.o $(ARCH)/client.o $(ARCH)/input.o $(ARCH)/scene.o
OBJS += $(ARCH)/native.o $(ARCH)/popup.o $(ARCH)/selection.o $(ARCH)/shell.o $(ARCH)/apps.o
ifeq ($(WAYLAND_GK_NATIVE),yes)
ifeq ($(WAYLAND_LEGACY),yes)
$(error WAYLAND_GK_NATIVE requires the current memfd/SCM_RIGHTS SDK)
endif
CFLAGS += -DEWWAYD_GK_NATIVE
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
SESSION = $(BUILD_DIR)/rootfs/bin/wlsession
all: $(TASK) $(if $(filter yes,$(WAYLAND_LEGACY) $(WAYLAND_GK_NATIVE)),,$(SESSION))

$(SESSION): $(ARCH)/wlsession.o $(addprefix $(BUILD_DIR)/lib/,libewoksys.a libgloss.a)
	$(LD) -Ttext=100 $(ARCH)/wlsession.o -o $@ -L$(BUILD_DIR)/lib $(EWOK_LIBC)

$(OBJS): wire.h server.h state.h native.h shell.h
$(ARCH)/client.o $(ARCH)/apps.o: apps.h
$(ARCH)/shell.o: ../xapps/Pinyin.inc

$(TASK): $(OBJS) $(addprefix $(BUILD_DIR)/lib/,libsocket.a libx.a libgraph.a libewoksys.a libgloss.a)
	$(LD) -Ttext=100 $(OBJS) -o $@ -L$(if $(filter yes,$(WAYLAND_LEGACY)),$(LEGACY_LIB_DIR),$(BUILD_DIR)/lib) -lsocket $(EWOK_LIB_X) $(EWOK_LIB_GRAPH) $(EWOK_LIBC)

clean:
	rm -f $(OBJS) $(TASK) $(if $(filter yes,$(WAYLAND_LEGACY) $(WAYLAND_GK_NATIVE)),,$(ARCH)/wlsession.o $(SESSION))
