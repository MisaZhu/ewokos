BUILD_DIR = ../build_$(ARCH)/$(HW)
TARGET_DIR = $(BUILD_DIR)/rootfs
ROOT_DIR = ..


DIRS = libs drivers bin sbin xwm/misa apps
all: mkdirs $(DIRS) theme_default
	@echo "all done."

# everything else links against the x libs
drivers bin sbin xwm/misa apps: libs
$(DIRS): mkdirs
	@$(MAKE) -C $@

# "default" x server theme fallback: a copy of opencde, for configs with no
# "theme" key. The opencde x-server pack now lives in projects/usr/x/themes
# (installed into rootfs by the projs phase); reach into its source tree here
# so the fallback stays a copy of opencde. The xwm side has no "default":
# every WM installs its own pack under usr/x/xwm/<name> via theme_install.
theme_default: $(DIRS)
	@mkdir -p ${TARGET_DIR}/usr/x/themes/default
	@cp -Rp ../../projects/usr/x/themes/opencde/. ${TARGET_DIR}/usr/x/themes/default/

.PHONY: all mkdirs clean theme_default $(DIRS)

mkdirs:
	@mkdir -p ${TARGET_DIR}/drivers
	@mkdir -p ${TARGET_DIR}/apps
	@mkdir -p ${TARGET_DIR}/sbin/x/xwm
	@mkdir -p ${TARGET_DIR}/bin/x
	@mkdir -p ${TARGET_DIR}/data ${TARGET_DIR}/usr ${TARGET_DIR}/etc
	@cp -Rp data/. ${TARGET_DIR}/data/
	@cp -Rp usr/. ${TARGET_DIR}/usr/
ifeq ($(WAYLAND),yes)
	@cp wayland-fonts/cn.ttf ${TARGET_DIR}/usr/system/fonts/wl-cn.ttf
	@cp wayland-fonts/OFL.txt ${TARGET_DIR}/usr/system/fonts/LICENSE-NotoSansSC
endif
	@cp -Rp etc/. ${TARGET_DIR}/etc/
	@mkdir -p ${TARGET_DIR}/usr/x/xwm

clean:
	@for dir in $(DIRS); do \
		$(MAKE) -C $$dir clean; \
	done
