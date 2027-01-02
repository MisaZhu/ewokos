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
	$(KERNEL_DIR)/kernel/include/trace_abi.h \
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
# GNU make runs compound recipes (&&, ;, |) via /bin/sh -c; the rootfs ships
# bash but no sh.  Guarantee the alias here, after every overlay copy, so it
# holds no matter which project staged bash (the native toolchain lives in
# the root-level devtools submodule and stages separately).  Only copies an
# already-built binary; no projects build is triggered from the system layer.
	@if [ -f $(FINAL_DIR)/bin/bash ] && [ ! -f $(FINAL_DIR)/bin/sh ]; then \
		cp -p $(FINAL_DIR)/bin/bash $(FINAL_DIR)/bin/sh; \
	fi
# Stage the SDK headers and archives at the FINAL_DIR root too, so the
# finished build dir holds the full SDK alongside the rootfs contents.
	@mkdir -p $(FINAL_DIR)/include $(FINAL_DIR)/usr/lib
	@cp -Rp $(BUILD_DIR)/include/. $(FINAL_DIR)/usr/include/
	@cp -Rp $(BUILD_DIR)/lib/. $(FINAL_DIR)/usr/lib/
# The projects usr tree (theme packs, fonts, filetypes) is staged into the
# rootfs by projs_build / the clean-projs branch only: a plain system build
# without `make projs` must not ship it.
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
# Daemon-writable config trees: xserverd (uid 'sys') persists the setup X
# pane's changes to /etc/x/x.json, wland (uid 'sys') persists setup Wi-Fi
# joins to /etc/wlan/network.json, netd (uid 'sys') persists setup Ethernet
# mode to /etc/network/<if>.json, and btd (uid 'sys') persists pairings to
# /etc/bt/bt.json.  The cp -r above masks 0777/0666 to 0755/0644 under umask
# 022, so restore daemon-writable dirs/files here after every overlay copy.
	@if [ -d $(FINAL_DIR)/etc/x ]; then chmod 0777 $(FINAL_DIR)/etc/x; fi
	@if [ -f $(FINAL_DIR)/etc/x/x.json ]; then chmod 0666 $(FINAL_DIR)/etc/x/x.json; fi
	@if [ -d $(FINAL_DIR)/etc/wlan ]; then chmod 0777 $(FINAL_DIR)/etc/wlan; fi
	@if [ -f $(FINAL_DIR)/etc/wlan/network.json ]; then chmod 0666 $(FINAL_DIR)/etc/wlan/network.json; fi
	@mkdir -p $(FINAL_DIR)/etc/network $(FINAL_DIR)/etc/bt
	@chmod 0777 $(FINAL_DIR)/etc/network $(FINAL_DIR)/etc/bt
	@if [ -f $(FINAL_DIR)/etc/bt/bt.json ]; then chmod 0666 $(FINAL_DIR)/etc/bt/bt.json; fi
	@touch $(FINAL_DIR)/etc/powerd.screen
	@chmod 0666 $(FINAL_DIR)/etc/powerd.screen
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
CLEAN_DEV_ONLY = $(filter dev,$(MAKECMDGOALS))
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
	mkdir -p $(BUILD_DIR)/rootfs
	cp -r $(EWOKOS_ROOT_DIR)/projects/usr $(BUILD_DIR)/rootfs/
	cp -r $(EWOKOS_ROOT_DIR)/projects/data $(BUILD_DIR)/rootfs/
	mkdir -p $(BUILD_DIR)/rootfs/data/books
	cp $(EWOKOS_ROOT_DIR)/docs/papers/* $(BUILD_DIR)/rootfs/data/books/
	@$(MAKE) final
endif

# Build the selected projects and stage the result.  Split out of the projs
# recipe so a menu cancel can skip build AND staging, and so `make -n` stays
# a pure dry-run: the projs line contains $(MAKE) and therefore executes even
# under -n -- anything chained onto it (cp, ...) would run for real.
.PHONY: projs_build
projs_build:
	$(MAKE) HW=$(HW) -C $(EWOKOS_ROOT_DIR)/projects PROJS_NOSEL=1 $(PROJS_SEL)
	mkdir -p $(BUILD_DIR)/rootfs
	cp -r $(EWOKOS_ROOT_DIR)/projects/usr $(BUILD_DIR)/rootfs/
	cp -r $(EWOKOS_ROOT_DIR)/projects/data $(BUILD_DIR)/rootfs/
	mkdir -p $(BUILD_DIR)/rootfs/data/books
	cp $(EWOKOS_ROOT_DIR)/docs/papers/* $(BUILD_DIR)/rootfs/data/books/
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

# `make dev` builds the root-level devtools submodule (the native EwokOS
# toolchain: GNU make + binutils + gcc/g++) and overlays its staged rootfs
# into FINAL_DIR via `final`, exactly like projs_build does for projects/.
# devtools is a single fixed submodule, so there is no selection menu; its
# own Makefile takes the ewokos root as a parameter (projects/make.inc idiom).
# Requires a prior system build: devtools compiles/links against the SDK
# headers/libs staged in $(BUILD_DIR), and stages its output into
# $(BUILD_DIR)/rootfs which `final` then consumes.  The recipe is $(MAKE)-only
# so `make -n dev` stays a dry run (sub-makes inherit -n).
.PHONY: dev dev_clean
dev:
ifeq ($(CLEAN_DEV_ONLY),)
	@if [ ! -f $(EWOKOS_ROOT_DIR)/devtools/Makefile ]; then \
		echo "dev: devtools submodule missing -- run 'git submodule update --init devtools'"; \
		exit 1; \
	fi
	$(MAKE) HW=$(HW) ARCH=$(ARCH) ewokos=$(abspath $(EWOKOS_ROOT_DIR)) -C $(EWOKOS_ROOT_DIR)/devtools
	@$(MAKE) final
else
	@:
endif

# `make clean dev` cleans only devtools (system outputs and the staged SDK are
# kept); the machine clean recipe branches on CLEAN_DEV_ONLY, like projs.
dev_clean:
	$(MAKE) HW=$(HW) ARCH=$(ARCH) ewokos=$(abspath $(EWOKOS_ROOT_DIR)) -C $(EWOKOS_ROOT_DIR)/devtools clean

# Swallow the forwarded project-name goals here; otherwise the outer make
# would die with "No rule to make target 'vulkan'" after projs finishes.
ifneq ($(PROJ_GOALS),)
.PHONY: $(PROJ_GOALS)
$(PROJ_GOALS):
	@:
endif
