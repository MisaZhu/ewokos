KERNEL_INPUT = ../kernel/kernel8.img
SYSTEM_ROOT = ../system/build_aarch64
RAMFS_STAGING = build/initramfs
ESP_STAGING = build/esp
INITRAMFS_MB ?= 16

KERNEL_IMAGE = kernel.bin
INITRAMFS_IMAGE = initramfs.img
LOADER_EFI = BOOTAA64.EFI
LOADER_ELF = boot.elf
LOADER_OBJ = boot.o

LOADER_SRC = ../../hardwares/qcom/8gen3/efi/main.c
LOADER_HEADER = ../../hardwares/qcom/8gen3/efi/efi.h
LOADER_LD = ../../hardwares/qcom/8gen3/efi/linker.ld
LOADER_PE = ../../hardwares/qcom/8gen3/efi/mkpefi.py

CC = aarch64-none-elf-gcc
LD = aarch64-none-elf-ld

LOADER_CFLAGS = -ffreestanding -fno-stack-protector -fno-stack-check \
	-fno-asynchronous-unwind-tables -fno-unwind-tables \
	-fPIE -fvisibility=hidden -mgeneral-regs-only -mstrict-align \
	-O2 -Wall -Wextra -I. -I../include -I../../hardwares/qcom/8gen3/efi \
	-DQCOM8GEN3_VIRT -DQCOM8GEN3_QEMU_TEST -DQCOM8GEN3_SD_ROOTFS

SYSTEM_FILES = \
	$(SYSTEM_ROOT)/etc/kernel/kernel.conf \
	$(SYSTEM_ROOT)/sbin/init

.PHONY: all efi kernel initramfs esp clean FORCE

all: esp

efi: $(LOADER_EFI)

kernel: $(KERNEL_IMAGE)

initramfs: $(INITRAMFS_IMAGE)

$(KERNEL_IMAGE): FORCE
	@if [ ! -f "$(KERNEL_INPUT)" ]; then \
		echo "ERROR: missing $(KERNEL_INPUT)"; \
		echo "       build it first: make -C ../kernel"; \
		exit 1; \
	fi
	cp -p "$(KERNEL_INPUT)" "$@"

$(INITRAMFS_IMAGE): FORCE
	@missing=0; for f in $(SYSTEM_FILES); do \
		if [ ! -f "$$f" ]; then echo "ERROR: missing system output $$f"; missing=1; fi; \
	done; if [ $$missing -ne 0 ]; then \
		echo "       build it first: make -C ../system"; \
		exit 1; \
	fi
	@rm -rf "$(RAMFS_STAGING)"
	@mkdir -p "$(RAMFS_STAGING)/etc/kernel" "$(RAMFS_STAGING)/sbin"
	@cp -p "$(SYSTEM_ROOT)/etc/kernel/kernel.conf" "$(RAMFS_STAGING)/etc/kernel/"
	@cp -p "$(SYSTEM_ROOT)/sbin/init" "$(RAMFS_STAGING)/sbin/"
	@dd if=/dev/zero of="$@" bs=1k count=$$(expr $(INITRAMFS_MB) \* 1024)
	@mke2fs -q -t ext3 -b 4096 -I 128 -F "$@"
	@cd "$(RAMFS_STAGING)" && find . -type f | e2cp -ap -G0 -O0 -d "$(abspath $@):/"
	@e2fsck -fy "$@" || test $$? -eq 1

esp: $(LOADER_EFI) $(KERNEL_IMAGE) $(INITRAMFS_IMAGE)
	@rm -rf "$(ESP_STAGING)"
	@mkdir -p "$(ESP_STAGING)/EFI/BOOT" "$(ESP_STAGING)/virt"
	@cp -p "$(LOADER_EFI)" "$(ESP_STAGING)/EFI/BOOT/BOOTAA64.EFI"
	@cp -p "$(KERNEL_IMAGE)" "$(ESP_STAGING)/virt/KERNEL.BIN"
	@cp -p "$(INITRAMFS_IMAGE)" "$(ESP_STAGING)/virt/INITRAMFS.IMG"

$(LOADER_EFI): $(LOADER_ELF) $(LOADER_PE)
	python3 $(LOADER_PE) $(LOADER_ELF) $(LOADER_EFI) 10

$(LOADER_ELF): $(LOADER_OBJ) $(LOADER_LD)
	$(LD) $(LOADER_OBJ) -T $(LOADER_LD) -e efi_main -o $@

$(LOADER_OBJ): $(LOADER_SRC) $(LOADER_HEADER) ../include/virt_platform.h
	$(CC) $(LOADER_CFLAGS) -c $< -o $@

clean:
	rm -f $(LOADER_OBJ) $(LOADER_ELF) $(LOADER_EFI) \
		$(KERNEL_IMAGE) $(INITRAMFS_IMAGE)
	rm -rf build

FORCE:
