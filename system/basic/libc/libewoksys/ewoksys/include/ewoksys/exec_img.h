#ifndef EWOK_EXEC_IMG_H
#define EWOK_EXEC_IMG_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Format-agnostic process image descriptor (SYS_EXEC_IMG).
 *
 * The kernel does not know ELF: user space parses the executable format
 * (exec_img_parse below) and hands the kernel this segment table plus an
 * entry point. The kernel only validates address ranges against the shm
 * backing and the user address space, then maps/copies - the same split as
 * seL4, where the kernel maps frames and the loader owns the ELF format.
 *
 * This layout is an ABI shared with the kernel; the mirror copy lives in
 * kernel/kernel/include/kernel/exec_img.h. Keep the two in sync; the size
 * checks below fail the build on layout drift.
 */

#define EXEC_IMG_SEG_MAX 64

/* Segment permission bits (same values as ELF PF_*, but the kernel treats
 * them as opaque permission flags, not as an ELF field). */
#define EXEC_IMG_PF_X 0x1
#define EXEC_IMG_PF_W 0x2

typedef struct {
	uint64_t vaddr;
	uint64_t span;    /* address span covered: max(memsz, filesz) */
	uint64_t filesz;  /* initialized bytes taken from the shm image */
	uint64_t offset;  /* byte offset of those bytes inside the shm image */
	uint32_t flags;   /* EXEC_IMG_PF_* */
	uint32_t _pad;
} exec_seg_t;

typedef struct {
	uint64_t entry;
	uint64_t image_size; /* caller's claim of valid bytes in the shm segment */
	uint32_t seg_num;
	uint32_t _pad;
	exec_seg_t segs[EXEC_IMG_SEG_MAX];
} exec_img_t;

#define EXEC_IMG_SIZE_CHECK(tag, type, expect) \
	typedef char tag[(sizeof(type) == (expect)) ? 1 : -1]

EXEC_IMG_SIZE_CHECK(exec_img_sizechk_seg, exec_seg_t, 40);
EXEC_IMG_SIZE_CHECK(exec_img_sizechk_img, exec_img_t, 2584);

/* Parse an ET_EXEC ELF image (ELFCLASS_32 or ELFCLASS_64) into the
 * descriptor. Returns 0 on success, -1 if the image is not a loadable
 * executable. Address-range policy stays kernel-side. */
int exec_img_parse(const void* image, uint32_t size, exec_img_t* img);

#ifdef __cplusplus
}
#endif

#endif