include config.mk

# Use bash so process substitution works for stderr filtering
SHELL := /bin/bash

LDS = mkos.lds.S

# Detect the host OS so QEMU is given host-appropriate parameters.  macOS
# (Darwin) uses the Cocoa display, Hypervisor.framework (hvf) acceleration and
# the coreaudio backend; Linux and other hosts use GTK, KVM and PulseAudio.
# HOST_OS is "macos" on Darwin, otherwise the lowercased `uname -s` (e.g.
# "linux").  Every derived default below stays `?=`-overridable on the command
# line, so e.g. cross-arch emulation on Linux can still force tcg:
#   make run QEMU_RUN_ACCEL=tcg QEMU_RUN_CPU=cortex-a72
UNAME_S := $(shell uname -s)
ifeq ($(UNAME_S),Darwin)
HOST_OS := macos
else
HOST_OS := $(shell echo '$(UNAME_S)' | tr 'A-Z' 'a-z')
endif

# Host-appropriate defaults for the GUI display backend, the audio backend and
# (in the aarch64 block below) the hardware accelerator + CPU model.
ifeq ($(HOST_OS),macos)
# Plain cocoa (no zoom-to-fit), same reason as the gtk branch below:
# zoom-to-fit keeps the window at the initial 640x480 console size and
# scales the guest framebuffer into it (tiny UI / letterbox bars). Without
# it the window resizes 1:1 to the ramfb resolution, which fits Mac screens
# at the default 1280x720 guest setting. The View menu's "Zoom To Fit"
# toggle remains available for oversized guest resolutions.
QEMU_GUI_DISPLAY ?= cocoa
QEMU_AUDIODEV ?= coreaudio
QEMU_HOST_ACCEL ?= hvf
QEMU_HOST_CPU ?= host
QEMU_MEM ?= 8192
else
# Plain gtk (no zoom-to-fit): zoom-to-fit pins the window at the initial
# console size and scales the guest framebuffer into it, so once fbdisplayd
# programs ramfb with /etc/display.json's resolution the UI shows up tiny
# and letterboxed (black bars) in the stale-aspect window. Without it the
# GTK window resizes to the guest resolution, matching the system setting.
# show-menubar=off drops the in-window QEMU menu bar so the window is
# exactly the guest framebuffer. Override with
# QEMU_GUI_DISPLAY=gtk,zoom-to-fit=on when the guest resolution is larger
# than the host monitor.
QEMU_GUI_DISPLAY ?= gtk,show-menubar=off
QEMU_AUDIODEV ?= pa
# KVM is not always usable on a Linux/other host: it needs the host CPU arch to
# match the aarch64 guest, an accessible /dev/kvm (user in the kvm group) and,
# inside a VM, nested virtualisation.  When any of those is missing QEMU aborts
# with "could not access kvm kernel module".  List tcg as a fallback so QEMU
# tries kvm first and silently drops to TCG otherwise.  -cpu max is valid under
# both accelerators (unlike -cpu host, which is KVM-only), so the same command
# line works whether or not kvm is available.
QEMU_HOST_ACCEL ?= kvm:tcg
QEMU_HOST_CPU ?= max
# 8 GB of guest RAM is fine under macOS hvf, but a TCG fallback on a Linux host
# must reserve the whole guest RAM in host memory up front and often fails with
# "cannot set up guest memory 'mach-virt.ram': Cannot allocate memory".  Default
# to a smaller 2 GB there; raise it (e.g. once KVM works, or on a big host) with
#   make run QEMU_MEM=8192
QEMU_MEM ?= 8192
endif

# Filter out harmless macOS Input Method Kit (IMK) console spam from QEMU's
# Cocoa display backend, e.g. "error messaging the mach port for
# IMKCFRunLoopWakeUpReliable". The serial console uses stdout, so filtering
# stderr keeps real QEMU errors visible while dropping this noise.  Only
# relevant on macOS; left empty elsewhere so no grep subprocess is spawned.
ifeq ($(HOST_OS),macos)
QEMU_STDERR_FILTER = 2> >(grep -v 'IMKCFRunLoopWakeUpReliable' >&2)
else
QEMU_STDERR_FILTER =
endif

ifeq ($(ARCH), aarch64)
	OS_IMG = kernel8.img
	OS_ELF = kernel8.elf
	QEMU_CMD = qemu-system-aarch64
	QEMU_EFI_FIRMWARE ?= $(firstword $(wildcard \
		/opt/homebrew/share/qemu/edk2-aarch64-code.fd \
		/usr/local/share/qemu/edk2-aarch64-code.fd \
		/usr/share/qemu/edk2-aarch64-code.fd))
	# The virt BSP hardcodes 8 GB of physical RAM (bsp/hw_info_arch.c) and only
	# clamps it to MAX_USABLE_MEM_SIZE, so the size the kernel actually maps is
	# MAX_USABLE_MEM_SIZE -- NOT whatever QEMU's -m provides.  Derive it from
	# QEMU_MEM so the kernel maps exactly the RAM QEMU backs; otherwise a smaller
	# -m (e.g. the 2 GB TCG default on Linux) leaves init_allocable_mem() walking
	# page tables past the backed RAM and hanging right after the
	# "remapping kernel mem ... [OK]" line.  Changing QEMU_MEM therefore REQUIRES
	# rebuilding kernel8.img (make) before make run.
	# QEMU's emulated devices DMA through the emulator's cacheable host
	# mapping, so guest DMA buffers must stay cacheable too: a Non-cacheable
	# guest alias never sees used-ring writes left dirty in host CPU caches
	# under KVM (userspace virtio would time out on every request).
	ARCH_CFLAGS = -Wa,-march=armv8-a -DVIRT_GICV3 -DMAX_USABLE_MEM_SIZE='($(QEMU_MEM)ull*MB)' -DPTE_ATTR_SYS_DMA=PTE_ATTR_WRBACK -I../include
	ifeq ($(PAGE_SIZE),64k)
		QEMU_RUN_ACCEL ?= tcg
		QEMU_RUN_CPU ?= cortex-a72
		QEMU_GUI_ACCEL ?= tcg
		QEMU_GUI_CPU ?= cortex-a72
	else
		QEMU_RUN_ACCEL ?= $(QEMU_HOST_ACCEL)
		QEMU_RUN_CPU ?= $(QEMU_HOST_CPU)
		QEMU_GUI_ACCEL ?= $(QEMU_HOST_ACCEL)
		QEMU_GUI_CPU ?= $(QEMU_HOST_CPU)
	endif
	# The aarch64 BSP uses the GICv3 redistributor + ICC_* sysreg interface
	# (bsp/gic_v3.c).  QEMU's virt default is GICv2 for both hvf and TCG, which
	# has no redistributors and no ICC sysregs: every ICC access takes an
	# undefined-instruction trap (EC=0).  Force gic-version=3.  Do NOT add
	# virtualization=on: it switches QEMU's PSCI conduit from HVC to SMC and
	# the BSP's HVC CPU_ON would trap to an uninstalled EL2 vector.
	QEMU_RUN_FLAGS = -M $(QEMU_MACHINE),highmem=on,gic-version=3,accel=$(QEMU_RUN_ACCEL) -cpu $(QEMU_RUN_CPU) -m $(QEMU_MEM) \
		-serial mon:stdio -nographic
	# GUI: guest serial goes through a unix-socket chardev, NOT mon:stdio.
	# With -serial mon:stdio a terminal that stops draining (Ctrl-S flow
	# control, frozen/scrolled terminal app) blocks QEMU's main-loop chardev
	# write and freezes the whole guest mid-boot (sshd up, lighttpd never
	# starts).  A socket chardev is non-blocking: a stalled/absent client only
	# drops output, the guest keeps running.  The run targets attach the
	# terminal to the socket with nc -U so tty0 stays interactive; every byte
	# is also logged to $(QEMU_SERIAL_LOG), and the HMP monitor lives on
	# $(QEMU_MONITOR_SOCK) (attach: nc -U $(QEMU_MONITOR_SOCK)).
	QEMU_GUI_FLAGS = -M $(QEMU_MACHINE),highmem=on,gic-version=3,accel=$(QEMU_GUI_ACCEL) -cpu $(QEMU_GUI_CPU) -m $(QEMU_MEM) \
		-chardev socket,id=ser0,path=$(QEMU_SERIAL_SOCK),server=on,wait=off,logfile=$(QEMU_SERIAL_LOG) \
		-serial chardev:ser0 -monitor unix:$(QEMU_MONITOR_SOCK),server=on,wait=off -device ramfb \
		-display $(QEMU_GUI_DISPLAY)
else
	OS_IMG = kernel7.img
	OS_ELF = kernel7.elf
	QEMU_CMD = qemu-system-arm
	# arm32 virt tops out well below the aarch64 default; keep 1 GB unless
	# overridden (e.g. QEMU_MEM=128 to emulate a miyoo-sized board). Plain =
	# so a command-line QEMU_MEM still wins.
	QEMU_MEM = 1024
	QEMU_RUN_FLAGS = -M $(QEMU_MACHINE) -cpu cortex-a15 -m $(QEMU_MEM) -serial mon:stdio -nographic
	QEMU_GUI_FLAGS = -M $(QEMU_MACHINE) -cpu cortex-a15 -m $(QEMU_MEM) \
		-chardev socket,id=ser0,path=$(QEMU_SERIAL_SOCK),server=on,wait=off,logfile=$(QEMU_SERIAL_LOG) \
		-serial chardev:ser0 -monitor unix:$(QEMU_MONITOR_SOCK),server=on,wait=off -device ramfb \
		-display $(QEMU_GUI_DISPLAY)
	# The BSP must size physical RAM to what QEMU backs (-m), or the boot
	# allocator walks past backed memory; rebuild after changing QEMU_MEM.
	ARCH_CFLAGS = -march=armv7ve -DEWOKOS_MACHINE_VIRT_ARM32 -DVIRT_ARM_RAM_MB=$(QEMU_MEM)
endif

# Cores QEMU backs. The kernel BSP reads the actual count at boot via PSCI
# AFFINITY_INFO (get_cpu_cores), so QEMU_SMP needs no kernel rebuild: the
# same kernel8.img boots any -smp. Default 4 keeps the hvf guest light;
# raise it (e.g. QEMU_SMP=16) to exercise multi-row xcores legends.
QEMU_SMP ?= 4
ifeq ($(SMP), yes)
	QEMU_RUN_FLAGS += -smp $(QEMU_SMP)
	QEMU_GUI_FLAGS += -smp $(QEMU_SMP)
endif

EWOKOS_ROOT_DIR = ../..
MACHINE = virt
FINAL_SYS_DIR = ../system

ifeq ($(QEMU_DISPLAY_OPTS),cocoa)
QEMU_GUI_DISPLAY = cocoa,zoom-to-fit=on,zoom-interpolation=on
endif

QEMU_AUDIO_ENABLE ?= yes
# Guest serial sinks for the GUI targets (see QEMU_GUI_FLAGS note above).
QEMU_SERIAL_LOG ?= serial_gui_$(ARCH).log
QEMU_SERIAL_SOCK ?= qemu_serial_$(ARCH).sock
QEMU_MONITOR_SOCK ?= qemu_monitor_$(ARCH).sock
# Persist rootfs writes by default so ext2 changes made in the guest survive
# reboot. Use `make ... QEMU_SNAPSHOT=yes` when a disposable session is needed.
QEMU_SNAPSHOT ?= no
QEMU_AUDIO_ID ?= audio0
QEMU_AUDIO_ARGS = -audiodev $(QEMU_AUDIODEV),id=$(QEMU_AUDIO_ID)
# Default forwards: ssh (2222->22) plus lighttpd HTTP/HTTPS (8080->80,
# 8443->443) so the guest web server is reachable from the host browser.
QEMU_HOSTFWD ?= hostfwd=tcp:127.0.0.1:2222-:22,hostfwd=tcp:127.0.0.1:8080-:80,hostfwd=tcp:127.0.0.1:8443-:443
ifeq ($(strip $(QEMU_HOSTFWD)),)
QEMU_NETDEV ?= user,id=net0
else
QEMU_NETDEV ?= user,id=net0,$(QEMU_HOSTFWD)
endif
QEMU_NET_DEVICE ?= virtio-net-device,netdev=net0


ARCH_LD_FLAGS = --defsym=start_address=$(LOAD_ADDRESS)
ifeq ($(ARCH),arm)
ARCH_LD_FLAGS += --defsym=kernel_base=0x80000000
else
ARCH_LD_FLAGS += --defsym=kernel_base=0x4000000000
endif
ifeq ($(PAGE_SIZE),16k)
ARCH_LD_FLAGS += --defsym=page_align_size=0x4000
else ifeq ($(PAGE_SIZE),64k)
ARCH_LD_FLAGS += --defsym=page_align_size=0x10000
else
ARCH_LD_FLAGS += --defsym=page_align_size=0x1000
endif

include make.bsp
include $(EWOKOS_ROOT_DIR)/kernel/platform/${ARCH}/make.rule

QEMU_SNAPSHOT_ARGS =
QEMU_ESP_MODE = rw
ifeq ($(QEMU_SNAPSHOT),yes)
QEMU_SNAPSHOT_ARGS = -snapshot
QEMU_ESP_MODE = ro
endif
QEMU_STORAGE_ARGS = -drive file=$(FINAL_SYS_DIR)/root_$(ARCH).img,format=raw,id=blk0,if=none -device virtio-blk-device,drive=blk0
QEMU_COMMON_ARGS = -netdev $(QEMU_NETDEV) -device $(QEMU_NET_DEVICE)
QEMU_COMMON_ARGS += -fsdev local,id=fsdev0,path=$(HOME),security_model=none -device virtio-9p-device,fsdev=fsdev0,mount_tag=hostshare

ifeq ($(ARCH),arm)
QEMU_DIRECT_ARGS = -kernel $(OS_ELF) $(QEMU_SNAPSHOT_ARGS) $(QEMU_STORAGE_ARGS) $(QEMU_COMMON_ARGS)
else
QEMU_DIRECT_ARGS = -kernel $(OS_IMG) $(QEMU_SNAPSHOT_ARGS) $(QEMU_STORAGE_ARGS) $(QEMU_COMMON_ARGS)
QEMU_EFI_ARGS = -bios $(QEMU_EFI_FIRMWARE) $(QEMU_SNAPSHOT_ARGS) $(QEMU_STORAGE_ARGS) \
	-device qemu-xhci \
	-drive file=fat:$(QEMU_ESP_MODE):../efi/build/esp,format=raw,id=esp0,if=none \
	-device usb-storage,drive=esp0 $(QEMU_COMMON_ARGS)
endif
QEMU_ARGS = $(QEMU_DIRECT_ARGS)

QEMU_GUI_DIRECT_ARGS = $(QEMU_DIRECT_ARGS) -device virtio-tablet-device -device virtio-keyboard-device
QEMU_GUI_EFI_ARGS = $(QEMU_EFI_ARGS) -device virtio-tablet-device -device virtio-keyboard-device
ifeq ($(QEMU_AUDIO_ENABLE),yes)
QEMU_GUI_DIRECT_ARGS += $(QEMU_AUDIO_ARGS) -device virtio-sound-device,audiodev=$(QEMU_AUDIO_ID)
QEMU_GUI_EFI_ARGS += $(QEMU_AUDIO_ARGS) -device virtio-sound-device,audiodev=$(QEMU_AUDIO_ID)
endif

asm:
	$(OBJDUMP) -D $(BUILD_DIR)/$(OS_ELF) > $(BUILD_DIR)/kernel.asm

efi: $(OS_IMG)
	$(MAKE) -C ../efi

run: run-gui

run-headless:
	$(QEMU_CMD) $(QEMU_RUN_FLAGS) $(QEMU_ARGS) $(QEMU_STDERR_FILTER)

# Launch QEMU in the background, then attach this terminal to the guest
# serial socket so tty0 is interactive right here (guest echoes, host echo
# off).  Ctrl-C stops the whole VM (isig stays on); the trap restores the
# terminal even on abnormal exit.  opost+onlcr stay ON: the guest emits bare
# LF, so the host must map LF->CRLF or the boot log staircases across the
# screen (QEMU's old mon:stdio kept OPOST on for the same reason).
# Serial is always logged to $(QEMU_SERIAL_LOG); HMP monitor:
# nc -U $(QEMU_MONITOR_SOCK).
run-gui:
	@if [ -S $(QEMU_SERIAL_SOCK) ] && [ -n "$$(lsof -t $(QEMU_SERIAL_SOCK) 2>/dev/null)" ]; then \
		echo "a VM is already running on $(QEMU_SERIAL_SOCK); stop it first (or rm the stale socket)"; \
		exit 1; \
	fi
	@rm -f $(QEMU_SERIAL_SOCK) $(QEMU_MONITOR_SOCK)
	@$(QEMU_CMD) $(QEMU_GUI_FLAGS) $(QEMU_GUI_DIRECT_ARGS) $(QEMU_STDERR_FILTER) & QPID=$$!; \
	trap 'stty sane 2>/dev/null' INT EXIT; \
	for i in $$(seq 1 100); do [ -S $(QEMU_SERIAL_SOCK) ] && break; sleep 0.1; done; \
	if [ ! -S $(QEMU_SERIAL_SOCK) ]; then \
		echo "QEMU failed to start (no $(QEMU_SERIAL_SOCK))"; kill $$QPID 2>/dev/null; exit 1; \
	fi; \
	echo "tty0 attached, Ctrl-C stops the VM; serial log: $(QEMU_SERIAL_LOG); monitor: nc -U $(QEMU_MONITOR_SOCK)"; \
	stty raw -echo isig opost onlcr 2>/dev/null; \
	nc -U $(QEMU_SERIAL_SOCK); \
	stty sane 2>/dev/null; \
	kill $$QPID 2>/dev/null; wait $$QPID 2>/dev/null; true

run-gui-efi: efi
	$(QEMU_CMD) $(QEMU_GUI_FLAGS) $(QEMU_GUI_EFI_ARGS) $(QEMU_STDERR_FILTER)

run-efi: efi
	@if [ -z "$(QEMU_EFI_FIRMWARE)" ] || [ ! -f "$(QEMU_EFI_FIRMWARE)" ]; then \
		echo "ERROR: AArch64 EDK2 firmware not found; set QEMU_EFI_FIRMWARE=/path/to/edk2-aarch64-code.fd"; \
		exit 1; \
	fi
	$(QEMU_CMD) $(QEMU_GUI_FLAGS) $(QEMU_EFI_ARGS) $(QEMU_STDERR_FILTER)

run-headless-efi: efi
	@if [ -z "$(QEMU_EFI_FIRMWARE)" ] || [ ! -f "$(QEMU_EFI_FIRMWARE)" ]; then \
		echo "ERROR: AArch64 EDK2 firmware not found; set QEMU_EFI_FIRMWARE=/path/to/edk2-aarch64-code.fd"; \
		exit 1; \
	fi
	$(QEMU_CMD) $(QEMU_RUN_FLAGS) $(QEMU_EFI_ARGS) $(QEMU_STDERR_FILTER)

run-direct:
	$(QEMU_CMD) $(QEMU_GUI_FLAGS) $(QEMU_GUI_DIRECT_ARGS) $(QEMU_STDERR_FILTER)

run-headless-direct:
	$(QEMU_CMD) $(QEMU_RUN_FLAGS) $(QEMU_DIRECT_ARGS) $(QEMU_STDERR_FILTER)

run-gui-hvf:
	$(MAKE) run-gui QEMU_GUI_ACCEL=hvf QEMU_GUI_CPU=host

runasm: 
	$(QEMU_CMD) $(QEMU_RUN_FLAGS) $(QEMU_ARGS) -d in_asm $(QEMU_STDERR_FILTER)

debug:
	$(QEMU_CMD) $(QEMU_RUN_FLAGS) -gdb tcp::26000 -S $(QEMU_ARGS) $(QEMU_STDERR_FILTER)

debugasm:
	$(QEMU_CMD) $(QEMU_RUN_FLAGS) -d in_asm -gdb tcp::26000 -S $(QEMU_ARGS) $(QEMU_STDERR_FILTER)

gdb: 
	echo "target remote :26000" > /tmp/gdbinit
	arm-none-eabi-gdb $(BUILD_DIR)/$(OS_ELF) -x /tmp/gdbinit
	#gdb-multiarch $(BUILD_DIR)/$(OS_ELF) -x /tmp/gdbinit #for ubuntu 18.04 without arm-none-eabi-gdb

dts:
