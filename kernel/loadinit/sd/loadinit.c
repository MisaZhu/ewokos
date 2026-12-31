#include <readfs.h>
#include <stddef.h>
#include <kprintf.h>
#include <kernel/kernel.h>
#include <kernel/proc.h>
#include <kernel/system.h>
#include <mm/kmalloc.h>
#include <mm/shm.h>
#include <dev/sd.h>
#include <kstring.h>
#include "../elf.h"

__attribute__((weak)) const char* arch_init_program(void) {
    return "/sbin/init";
}

/*
 * Boot-only ELF parser (the seL4 elfloader analogy): the runtime kernel
 * takes a parsed image descriptor, but the very first image has no
 * user-space parser to rely on, so the boot loader owns the format here.
 * Format checks only - address-range policy is enforced by proc_load_image.
 */
static int32_t loadinit_elf_parse(const uint8_t* image, uint32_t size, exec_img_t* img) {
    struct elf_header h32;
    struct elf64_header h64;
    bool is32;
    uint64_t phoff, entry;
    uint32_t phnum, phsize, i;

    if(size < sizeof(struct elf_header))
        return -1;
    memcpy(&h32, image, sizeof(h32));
    if(h32.ident.magic != ELF_MAGIC)
        return -1;

    if(h32.ident.class == ELFCLASS_32) {
        is32 = true;
        if(h32.type != ELFTYPE_EXECUTABLE)
            return -1;
        phoff = h32.phoff;
        phnum = h32.phnum;
        entry = h32.entry;
        phsize = sizeof(struct elf_program_header);
    }
    else if(h32.ident.class == ELFCLASS_64) {
        is32 = false;
        if(size < sizeof(struct elf64_header))
            return -1;
        memcpy(&h64, image, sizeof(h64));
        if(h64.type != ELFTYPE_EXECUTABLE)
            return -1;
        phoff = h64.phoff;
        phnum = h64.phnum;
        entry = h64.entry;
        phsize = sizeof(struct elf64_program_header);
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
        const uint8_t* ph = image + (uint32_t)phoff + i * phsize;
        uint64_t vaddr, memsz, filesz, offset, span;
        uint32_t flags, type;

        if(is32) {
            struct elf_program_header p;
            memcpy(&p, ph, sizeof(p));
            type = p.type;
            vaddr = p.vaddr;
            memsz = p.memsz;
            filesz = p.filesz;
            offset = p.off;
            flags = p.flags;
        }
        else {
            struct elf64_program_header p;
            memcpy(&p, ph, sizeof(p));
            type = p.type;
            vaddr = p.vaddr;
            memsz = p.memsz;
            filesz = p.filesz;
            offset = p.off;
            flags = p.flags;
        }

        /* Only PT_LOAD describes memory to map; metadata headers
         * (PT_GNU_STACK, PT_NOTE, ...) are not image regions. */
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

int32_t load_init_proc(void) {
    const char* prog = arch_init_program();
    int32_t sz;

    char* elf = read_fs(prog, &sz);
    if(elf == NULL)
        return -1;
    if(sz <= 0) {
        kfree(elf);
        return -1;
    }

    /* Parse the ELF here in the boot loader; the kernel only maps. */
    exec_img_t* img = (exec_img_t*)kmalloc(sizeof(exec_img_t));
    if(img == NULL) {
        kfree(elf);
        return -1;
    }
    if(loadinit_elf_parse((const uint8_t*)elf, (uint32_t)sz, img) != 0) {
        kfree(img);
        kfree(elf);
        return -1;
    }

    /* Create the init process first */
    proc_t *proc = proc_create(TASK_TYPE_PROC, NULL);
    if(proc == NULL) {
        kfree(img);
        kfree(elf);
        return -1;
    }
    strcpy(proc->info.cmd, prog);
    proc->info.uid = 0;
    proc_space_activate(proc->space);

    /* Allocate shm and map it into the new process, then copy ELF image */
    int32_t shm_id = shm_get(0, sz, 0666);
    if(shm_id <= 0) {
        kfree(img);
        kfree(elf);
        return -1;
    }
    uint8_t* shm_buf = (uint8_t*)shm_proc_map(proc, shm_id);
    if(shm_buf == NULL) {
        shm_ctrl(shm_id, 0); /* IPC_RMID */
        kfree(img);
        kfree(elf);
        return -1;
    }
    memcpy(shm_buf, elf, sz);
    kfree(elf);

    /* cmd was set above; the shm stays attached on failure, so drop it here */
    int32_t res = proc_load_image(proc, NULL, shm_id, img);
    kfree(img);
    if(res != 0) {
        shm_proc_unmap(proc, shm_buf);
        shm_ctrl(shm_id, 0); /* IPC_RMID */
    }
    return res;
}
