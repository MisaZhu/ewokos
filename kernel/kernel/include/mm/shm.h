#ifndef SHAREMEM_H
#define SHAREMEM_H

#include <stdint.h>
#include <kernel/proc.h>

void    shm_init(void);
int32_t shm_get(int32_t key, uint32_t size, int32_t flag);
void*   shm_map(proc_t* proc, int32_t key, uint32_t size, int32_t flag, int32_t* id);
uint64_t shm_alloced_size(void);
//void*   shm_raw(int32_t id);

void*   shm_proc_map(proc_t* proc, int32_t id);
/* Capability-authorized attach (SYS_PROC_SHM_MAP_CAP): resolves the segment
   by id AND instance uuid; CAP_W -> writable view, otherwise read-only. */
void*   shm_proc_map_cap(proc_t* proc, int32_t id, uint32_t uuid, uint32_t cap_rights);
/* Live-segment instance uuid (0 = no live segment) and owner pid (-1 = none),
   for the cap layer's mint/check paths. */
uint32_t shm_get_uuid(int32_t id);
int32_t shm_get_owner(int32_t id);
int32_t shm_proc_unmap(proc_t* proc, void *p);
int32_t shm_proc_unmap_by_id(proc_t* proc, uint32_t id, bool free_it);
int32_t shm_ctrl(int32_t id, int32_t cmd);
int32_t shm_proc_ctrl(proc_t* proc, int32_t id, int32_t cmd);
ewokos_addr_t shm_size(int32_t id);
int32_t shm_set_owner(uint32_t id, int32_t pid);
void    shm_release_orphans(int32_t owner_pid);
/* Physical address of vaddr inside a segment: every shm segment is backed
   by one dynamically claimed contiguous physical run. */
ewokos_addr_t shm_phy_addr(int32_t id, ewokos_addr_t vaddr);
/* Whether page_move compaction may relocate a physical page: 0 when it lies
   inside a live segment's run (devices hold the physical address, which a
   PTE retarget alone cannot update), 1 otherwise. */
int32_t shm_page_movable(ewokos_addr_t paddr);

#endif