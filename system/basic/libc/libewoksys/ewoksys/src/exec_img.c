#include <ewoksys/exec_img.h>
#include <string.h>
#include <stdbool.h>

/*
 * User-space ELF exec parser: the kernel is ELF-free (SYS_EXEC_IMG takes a
 * parsed image descriptor), so the executable format is owned here in
 * libewoksys. The on-disk structs below are private to this file: libc
 * builds before libs/elf installs its headers, so <elf/elf.h> is not
 * available at this layer.
 */

#define ELF_MAGIC 0x464C457FU
#define ELF_PT_LOAD 1
#define ELFTYPE_EXECUTABLE 2
#define ELFCLASS_32 1
#define ELFCLASS_64 2

typedef struct {
	uint32_t magic;
	uint8_t  cls;
	uint8_t  data;
	uint8_t  version;
	uint8_t  osabi;
	uint8_t  abiversion;
	uint8_t  pad;
	uint8_t  resv[4];
} elf_ident_t;

typedef struct {
	elf_ident_t ident;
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
} elf_header_t;

typedef struct {
	uint32_t type;
	uint32_t off;
	uint32_t vaddr;
	uint32_t paddr;
	uint32_t filesz;
	uint32_t memsz;
	uint32_t flags;
	uint32_t align;
} elf_program_header_t;

typedef struct {
	elf_ident_t ident;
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
} elf64_header_t;

typedef struct {
	uint32_t type;
	uint32_t flags;
	uint64_t off;
	uint64_t vaddr;
	uint64_t paddr;
	uint64_t filesz;
	uint64_t memsz;
	uint64_t align;
} elf64_program_header_t;

/* On-disk layouts are ABI-fixed; fail the build on drift (C99 trick,
 * same convention as libs/elf's elf_dyn.h). */
#define EXEC_ELF_SIZE_CHECK(tag, type, expect) \
	typedef char tag[(sizeof(type) == (expect)) ? 1 : -1]

EXEC_ELF_SIZE_CHECK(exec_elf_sizechk_ident, elf_ident_t,            16);
EXEC_ELF_SIZE_CHECK(exec_elf_sizechk_hdr32, elf_header_t,           52);
EXEC_ELF_SIZE_CHECK(exec_elf_sizechk_ph32,  elf_program_header_t,   32);
EXEC_ELF_SIZE_CHECK(exec_elf_sizechk_hdr64, elf64_header_t,         64);
EXEC_ELF_SIZE_CHECK(exec_elf_sizechk_ph64,  elf64_program_header_t, 56);

int exec_img_parse(const void* image, uint32_t size, exec_img_t* img) {
	const uint8_t* base = (const uint8_t*)image;
	elf_header_t h32;
	elf64_header_t h64;
	bool is32;
	uint64_t phoff, entry;
	uint32_t phnum, phsize, i;

	if(image == NULL || img == NULL)
		return -1;
	if(size < sizeof(elf_header_t))
		return -1;
	memcpy(&h32, base, sizeof(h32));
	if(h32.ident.magic != ELF_MAGIC)
		return -1;

	if(h32.ident.cls == ELFCLASS_32) {
		is32 = true;
		if(h32.type != ELFTYPE_EXECUTABLE)
			return -1;
		phoff = h32.phoff;
		phnum = h32.phnum;
		entry = h32.entry;
		phsize = sizeof(elf_program_header_t);
	}
	else if(h32.ident.cls == ELFCLASS_64) {
		is32 = false;
		if(size < sizeof(elf64_header_t))
			return -1;
		memcpy(&h64, base, sizeof(h64));
		if(h64.type != ELFTYPE_EXECUTABLE)
			return -1;
		phoff = h64.phoff;
		phnum = h64.phnum;
		entry = h64.entry;
		phsize = sizeof(elf64_program_header_t);
	}
	else {
		return -1;
	}

	/* the whole header table must lie inside the image */
	if(phnum == 0 || phnum > EXEC_IMG_SEG_MAX)
		return -1;
	if(phoff > size || (uint64_t)phnum * phsize > (uint64_t)size - phoff)
		return -1;

	memset(img, 0, sizeof(exec_img_t));
	img->entry = entry;
	img->image_size = size;

	for(i = 0; i < phnum; i++) {
		const uint8_t* ph = base + (uint32_t)phoff + i * phsize;
		uint64_t vaddr, memsz, filesz, offset, span;
		uint32_t flags, type;

		if(is32) {
			elf_program_header_t p;
			memcpy(&p, ph, sizeof(p));
			type = p.type;
			vaddr = p.vaddr;
			memsz = p.memsz;
			filesz = p.filesz;
			offset = p.off;
			flags = p.flags;
		}
		else {
			elf64_program_header_t p;
			memcpy(&p, ph, sizeof(p));
			type = p.type;
			vaddr = p.vaddr;
			memsz = p.memsz;
			filesz = p.filesz;
			offset = p.off;
			flags = p.flags;
		}

		/* Only PT_LOAD describes memory to map. Treating the metadata
		 * headers as segments is not harmless: PT_GNU_STACK carries
		 * vaddr 0 with PF_W, which would drag the kernel's rw_heap_base
		 * down to 0 and make the COW / lazy-backing range cover the
		 * read-only text. */
		if(type != ELF_PT_LOAD)
			continue;

		/* file bytes that are not in the image are not loaded */
		if(offset >= size) {
			offset = 0;
			filesz = 0;
		}
		else if(filesz > (uint64_t)size - offset) {
			filesz = (uint64_t)size - offset;
		}

		span = (memsz > filesz) ? memsz : filesz;
		exec_seg_t* s = &img->segs[img->seg_num];
		s->vaddr = vaddr;
		s->span = span;
		s->filesz = filesz;
		s->offset = offset;
		s->flags = flags;
		img->seg_num++;
	}

	if(img->seg_num == 0)
		return -1;
	return 0;
}