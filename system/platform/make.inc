KERNEL_DIR = $(EWOKOS_ROOT_DIR)/kernel
KERNEL_H = \
	$(KERNEL_DIR)/kernel/include/proto_t.h \
	$(KERNEL_DIR)/kernel/include/syscalls.h \
	$(KERNEL_DIR)/kernel/include/cap.h \
	$(KERNEL_DIR)/kernel/include/signals.h \
	$(KERNEL_DIR)/kernel/include/interrupt.h \
	$(KERNEL_DIR)/kernel/include/sysinfo.h \
	$(KERNEL_DIR)/kernel/include/kevent.h \
	$(KERNEL_DIR)/kernel/include/procinfo.h \
	$(KERNEL_DIR)/platform/$(ARCH)/arch/common/include/arch_context.h \
	$(KERNEL_DIR)/platform/$(ARCH)/arch/common/include/ewokos_config.h

LIBEWOKSYS_DIR = $(EWOKOS_ROOT_DIR)/system/basic/libc/libewoksys

kernel_heads:
	mkdir -p ${BUILD_DIR}/include
	mkdir -p ${BUILD_DIR}/lib
	mkdir -p ${BUILD_DIR}/rootfs
	cp -p $(KERNEL_H) $(BUILD_DIR)/include/

ewok_heads:
# pre-install libc headers so libs (arch/bsp) built before basic can use
# pthread.h/sys/*.h (same set as libewoksys install_headers)
	mkdir -p $(BUILD_DIR)/include/ewoksys $(BUILD_DIR)/include/sys
	cp -Rp $(LIBEWOKSYS_DIR)/ewoksys/include/ewoksys/* $(BUILD_DIR)/include/ewoksys/
	cp -Rp $(LIBEWOKSYS_DIR)/include/sys/* $(BUILD_DIR)/include/sys/
	cp -p $(LIBEWOKSYS_DIR)/include/*.h $(BUILD_DIR)/include/

FINAL_DIR = build_$(ARCH)

final:
	@mkdir -p $(FINAL_DIR)
	@cp -r $(BUILD_DIR)/rootfs/* $(FINAL_DIR)/
# Ship the projects usr tree (theme packs, fonts, filetypes) straight into
# the final dir as one whole-directory copy at the end.
	@cp -r $(EWOKOS_ROOT_DIR)/projects/usr $(FINAL_DIR)/
	@rm -fr $(BUILD_DIR)/rootfs
# Permission normalization: init runs the boot profiles as uid 'sys' once a
# cap policy is present, so every packed file must be other-readable and
# every executable other-executable. A build step running under a restrictive
# umask (e.g. 077) otherwise leaves 0700 binaries / 0600 data files that sys
# cannot exec or read -- the daemons then die silently at boot (no GUI).
# cp preserves those modes, and `sd` packs them verbatim (e2cp -ap).
	@find $(FINAL_DIR) -type f -exec chmod a+r {} +
	@find $(FINAL_DIR) -type d -exec chmod a+rx {} +
	@find $(FINAL_DIR) -type f -perm -u+x -exec chmod a+x {} +
# xserverd (uid 'sys') persists the setup X pane's changes to /etc/x/x.json;
# the dir/file must be daemon-writable regardless of the provisioning uid
# (same pattern as /etc/wlan). Runs here, after every board overlay copy.
	@if [ -d $(FINAL_DIR)/etc/x ]; then chmod 0777 $(FINAL_DIR)/etc/x; fi
	@if [ -f $(FINAL_DIR)/etc/x/x.json ]; then chmod 0666 $(FINAL_DIR)/etc/x/x.json; fi
	@echo "all done."

# `make projs` with no project goals opens an interactive checkbox menu
# (tools/projsel.sh) to pick which projects/ dirs to build; `make projs <dir>
# ...` builds only the named ones (e.g. `make projs vulkan`).  The extra goals
# are matched against real projects/ subdirs and forwarded to projects/Makefile,
# which still honors its ordering edges (vulkan: opengl, ...), so staged libs
# are refreshed before the selected project links.  Anything not a projects/
# dir (clean, sd, ...) is left untouched.  The menu knows the same edges
# (projects/Makefile list_deps -> projsel.sh -D): picking a project also
# selects the projects it depends on.  The menu is skipped (build all, the
# legacy behavior) when stdin is not a tty, under make -n, or with
# PROJS_NOSEL=1.  Cancelling the menu (projsel.sh exit 3) stops cleanly with
# a message -- no build, no staging, and no make error.
ifneq ($(filter projs,$(MAKECMDGOALS)),)
PROJ_DIRS = $(notdir $(patsubst %/,%,$(wildcard $(EWOKOS_ROOT_DIR)/projects/*/)))
PROJ_GOALS = $(filter $(PROJ_DIRS),$(filter-out projs,$(MAKECMDGOALS)))
PROJ_DRYRUN = $(findstring n,$(firstword $(MAKEFLAGS)))
endif

# `make clean projs` cleans only projects/ (system outputs and the staged SDK
# are kept); `make clean projs <dir> ...` cleans just the named project dirs.
# Each machine's clean recipe branches on CLEAN_PROJS_ONLY to projs_clean.
ifneq ($(filter clean,$(MAKECMDGOALS)),)
CLEAN_PROJS_ONLY = $(filter projs,$(MAKECMDGOALS))
endif

projs:
ifeq ($(CLEAN_PROJS_ONLY),)
	@goals="$(PROJ_GOALS)"; \
	if [ -z "$$goals" ] && [ -z "$(PROJS_NOSEL)" ] && [ -z "$(PROJ_DRYRUN)" ] && [ -t 0 ]; then \
		dirs=$$($(MAKE) --no-print-directory -C $(EWOKOS_ROOT_DIR)/projects list_dirs); \
		deps=$$($(MAKE) --no-print-directory -C $(EWOKOS_ROOT_DIR)/projects list_deps 2>/dev/null); \
		goals=$$(bash $(EWOKOS_ROOT_DIR)/tools/projsel.sh -r $(EWOKOS_ROOT_DIR)/projects -s "$${XDG_CACHE_HOME:-$$HOME/.cache}/ewokos/projs.last" -D "$$deps" $$dirs); rc=$$?; \
		if [ $$rc -eq 3 ]; then \
			echo "projs: cancelled."; exit 0; \
		elif [ $$rc -ne 0 ]; then \
			exit $$rc; \
		fi; \
	fi; \
	$(MAKE) HW=$(HW) projs_build PROJS_SEL="$$goals"
else
	@:
	cp -r $(EWOKOS_ROOT_DIR)/projects/usr $(EWOKOS_ROOT_DIR)/system/build_$(ARCH)/$(HW)/rootfs/
	cp -r $(EWOKOS_ROOT_DIR)/projects/data $(EWOKOS_ROOT_DIR)/system/build_$(ARCH)/$(HW)/rootfs/
	mkdir -p $(EWOKOS_ROOT_DIR)/system/build_$(ARCH)/$(HW)/rootfs/data/books
	cp $(EWOKOS_ROOT_DIR)/docs/papers/* $(EWOKOS_ROOT_DIR)/system/build_$(ARCH)/$(HW)/rootfs/data/books/
	@$(MAKE) final
endif

# Build the selected projects and stage the result.  Split out of the projs
# recipe so a menu cancel can skip build AND staging, and so `make -n` stays
# a pure dry-run: the projs line contains $(MAKE) and therefore executes even
# under -n -- anything chained onto it (cp, ...) would run for real.
.PHONY: projs_build
projs_build:
	$(MAKE) HW=$(HW) -C $(EWOKOS_ROOT_DIR)/projects PROJS_NOSEL=1 $(PROJS_SEL)
	cp -r $(EWOKOS_ROOT_DIR)/projects/usr $(EWOKOS_ROOT_DIR)/system/build_$(ARCH)/$(HW)/rootfs/
	cp -r $(EWOKOS_ROOT_DIR)/projects/data $(EWOKOS_ROOT_DIR)/system/build_$(ARCH)/$(HW)/rootfs/
	mkdir -p $(EWOKOS_ROOT_DIR)/system/build_$(ARCH)/$(HW)/rootfs/data/books
	cp $(EWOKOS_ROOT_DIR)/docs/papers/* $(EWOKOS_ROOT_DIR)/system/build_$(ARCH)/$(HW)/rootfs/data/books/
	@$(MAKE) final

# Projects-only clean, driven from the machine clean recipe.  PROJ_CLEAN_DIRS
# is passed on the command line by the caller (a sub-make re-parses this file
# with MAKECMDGOALS=projs_clean, so PROJ_GOALS would be empty here).
projs_clean:
ifneq ($(PROJ_CLEAN_DIRS),)
	@for dir in $(PROJ_CLEAN_DIRS); do \
		$(MAKE) HW=$(HW) -C $(EWOKOS_ROOT_DIR)/projects/$$dir clean; \
	done
else
	$(MAKE) HW=$(HW) -C $(EWOKOS_ROOT_DIR)/projects clean
endif

# Swallow the forwarded project-name goals here; otherwise the outer make
# would die with "No rule to make target 'vulkan'" after projs finishes.
ifneq ($(PROJ_GOALS),)
.PHONY: $(PROJ_GOALS)
$(PROJ_GOALS):
	@:
endif
