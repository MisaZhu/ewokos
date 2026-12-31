#ifndef LOADINIT_ELF_H
#define LOADINIT_ELF_H

#include <stdint.h>

/*
 * Boot-only ELF definitions (the seL4 elfloader analogy).
 *
 * The runtime kernel is ELF-free: SYS_EXEC_IMG takes a parsed, format-
 * agnostic image descriptor (kernel/exec_img.h). Only this boot loader
 * still reads ELF, because somebody has to build the root task's image
 * before any user-space parser exists - the same split seL4 makes between
 * its boot-time elfloader and the kernel proper. Do not include this
 * header from kernel/kernel.
 */

#define ELF_MAGIC 0x464C457FU

/* Only PT_LOAD describes memory to map; anything else is metadata. */
#define ELF_PT_LOAD 1

enum elf_type {
	ELFTYPE_NONE        = 0,
	ELFTYPE_RELOCATABLE = 1,
	ELFTYPE_EXECUTABLE  = 2
};

enum elf_class {
	ELFCLASS_NONE       = 0,
	ELFCLASS_32         = 1,
	ELFCLASS_64         = 2
};

struct elf_ident {
	uint32_t magic;
	uint8_t  class;
	uint8_t  data;
	uint8_t  version;
	uint8_t  osabi;
	uint8_t  abiversion;
	uint8_t  pad;
	uint8_t  resv[4];
};

struct elf_header {
	struct elf_ident ident;
	uint16_t type;
	uint16_t machine;
	uint32_t version;
	uint32_t entry;
	uint32_t phoff;
	uint32_t shoff;
	uint32_t flags;
	uint16_t ehsize;
	uint16_t phentsize;
	uint16_t phnum;
	uint16_t shentsize;
	uint16_t shnum;
	uint16_t shstrndx;
};

struct elf_program_header {
	uint32_t type;
	uint32_t off;
	uint32_t vaddr;
	uint32_t paddr;
	uint32_t filesz;
	uint32_t memsz;
	uint32_t flags;
	uint32_t align;
};

struct elf64_header {
	struct elf_ident ident;
	uint16_t type;
	uint16_t machine;
	uint32_t version;
	uint64_t entry;
	uint64_t phoff;
	uint64_t shoff;
	uint32_t flags;
	uint16_t ehsize;
	uint16_t phentsize;
	uint16_t phnum;
	uint16_t shentsize;
	uint16_t shnum;
	uint16_t shstrndx;
};

struct elf64_program_header {
	uint32_t type;
	uint32_t flags;
	uint64_t off;
	uint64_t vaddr;
	uint64_t paddr;
	uint64_t filesz;
	uint64_t memsz;
	uint64_t align;
};

/* On-disk layouts are ABI-fixed; fail the build on drift (C99 trick,
 * same convention as libs/elf's elf_dyn.h). */
#define LOADINIT_ELF_SIZE_CHECK(tag, type, expect) \
	typedef char tag[(sizeof(type) == (expect)) ? 1 : -1]

LOADINIT_ELF_SIZE_CHECK(loadinit_sizechk_ident, struct elf_ident,            16);
LOADINIT_ELF_SIZE_CHECK(loadinit_sizechk_hdr32, struct elf_header,           52);
LOADINIT_ELF_SIZE_CHECK(loadinit_sizechk_ph32,  struct elf_program_header,   32);
LOADINIT_ELF_SIZE_CHECK(loadinit_sizechk_hdr64, struct elf64_header,         64);
LOADINIT_ELF_SIZE_CHECK(loadinit_sizechk_ph64,  struct elf64_program_header, 56);

#endif