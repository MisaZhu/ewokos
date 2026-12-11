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

__attribute__((weak)) const char* arch_init_program(void) {
    return "/sbin/init";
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

    /* Create the init process first */
    proc_t *proc = proc_create(TASK_TYPE_PROC, NULL);
    if(proc == NULL) {
        kfree(elf);
        return -1;
    }
    strcpy(proc->info.cmd, prog);
    proc->info.uid = 0;
    proc_space_activate(proc->space);

    /* Allocate shm and map it into the new process, then copy ELF image */
    int32_t shm_id = shm_get(0, sz, 0666);
    if(shm_id <= 0) {
        kfree(elf);
        return -1;
    }
    uint8_t* shm_buf = (uint8_t*)shm_proc_map(proc, shm_id);
    if(shm_buf == NULL) {
        shm_ctrl(shm_id, 0); /* IPC_RMID */
        kfree(elf);
        return -1;
    }
    memcpy(shm_buf, elf, sz);
    kfree(elf);

    /* cmd was set above; the shm stays attached on failure, so drop it here */
    int32_t res = proc_load_elf(proc, NULL, shm_id, sz);
    if(res != 0) {
        shm_proc_unmap(proc, shm_buf);
        shm_ctrl(shm_id, 0); /* IPC_RMID */
    }
    return res;
}
