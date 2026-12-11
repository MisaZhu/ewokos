/*
 * RISC-V process arch hooks.
 *
 * Strong override of the weak default in the common kernel/kernel/src/proc.c
 * (declared in <kernel/proc.h>).
 *
 * Only arch_clone_pte_prot is provided. The anonymous-mapping (DL) window is
 * enabled on every architecture, so fork's deep copy of a parent's window pages
 * must re-create each page with the same access permission the parent entry
 * already had. Without this override the weak default returns -1 and any fork
 * of a process that mapped the window (via dlopen or plain mmap) fails.
 *
 * Execute-never is deliberately NOT implemented here: on riscv the window only
 * guarantees text=read-only / data=read-write. arch_mark_pte_noexec stays the
 * weak no-op, so the X bit of the 3-bit permission field is left as map_page
 * set it (both AP_RW_R -> R+X and AP_RW_RW -> RWX keep X). Read-only text is
 * still enforced because map_page writes the permission bits and the window
 * lies outside the range copy_on_write() repairs, so a store into it is a
 * genuine fault.
 */
#include <kernel/proc.h>
#include <mm/mmu_arch.h>

/*
 * riscv carries the user thread register (tp) in the trap frame, so a cloned
 * thread context inherits the creator's tp. Clear it: the new thread must
 * allocate its own emutls block rather than reuse - and on exit free - the
 * creator's. aarch64 moves TLS through proc_switch hooks and needs no override.
 */
void arch_proc_thread_tls_reset(context_t* ctx) {
    ctx->tp = 0;
}

int32_t arch_clone_pte_prot(page_dir_entry_t* to_vm, ewokos_addr_t vaddr,
                void* page, page_dir_entry_t* from_vm) {
    /*
     * riscv's get_page_table_entry returns the base of the leaf (level0) table,
     * not the entry for vaddr, so index it with PAGE_INDEX to reach the PTE.
     */
    page_table_entry_t* table = get_page_table_entry(from_vm, vaddr);
    page_table_entry_t* src = (table != NULL) ? &table[PAGE_INDEX(vaddr)] : NULL;
    uint32_t ap = AP_RW_RW;

    /*
     * Recover the AP_RW_* the parent entry was mapped with. set_pte_permission
     * encodes it as user = (permissions != AP_RW_D) and the W bit (permission
     * bit1) = (permissions == AP_RW_RW), so invert that here. The caller
     * resolved a physical address through the source entry, so it is valid;
     * defaulting to writable on a surprise can never lose the read-only bit of
     * a mapping that was actually read-only.
     */
    if(src != NULL && src->valid) {
        if(!src->user)
            ap = AP_RW_D;
        else if((src->permission & 2) == 0)
            ap = AP_RW_R;
        else
            ap = AP_RW_RW;
    }

    /* map_page_ref, not map_page: this is a fresh page the child owns alone, so
       it needs its own reference for unmap_page_ref to release later. */
    if(map_page_ref(to_vm, vaddr, V2P(page), ap, PTE_ATTR_WRBACK) != 0)
        return -1;
    return 0;
}

/*
 * User-visible access of the leaf PTE mapping vaddr, for the syscall-boundary
 * buffer checks in proc.c (user_read_ok / user_write_ok): -1 = not mapped,
 * 0 = mapped kernel-only, 1 = user read-only, 2 = user read-write.
 */
int32_t arch_user_page_access(page_dir_entry_t* vm, ewokos_addr_t vaddr) {
    /* get_page_table_entry returns the leaf table base, see arch_clone_pte_prot */
    page_table_entry_t* table = get_page_table_entry(vm, vaddr);
    page_table_entry_t* pte = (table != NULL) ? &table[PAGE_INDEX(vaddr)] : NULL;
    if(pte == NULL || !pte->valid)
        return -1;
    if(!pte->user)
        return 0;
    if((pte->permission & 2) == 0)
        return 1;
    return 2;
}


#ifdef RV64_USER_VECTOR
#include <arch_context.h>
unsigned long riscv_user_vlenb;

/* Called only on a board providing RVV, before the first user context. */
unsigned long riscv_probe_user_vector(void)
{
    unsigned long saved, current, bytes = 0;
    __asm__ volatile("csrrs %0, sstatus, %1" : "=r"(saved) : "r"(0x600UL));
    __asm__ volatile("csrr %0, sstatus" : "=r"(current));
    if (current & 0x600UL)
        __asm__ volatile("csrr %0, 0xc22" : "=r"(bytes));
    __asm__ volatile("csrw sstatus, %0" :: "r"(saved));
    riscv_user_vlenb = bytes <= RV64_MAX_VLENB ? bytes : 0;
    return riscv_user_vlenb;
}
#endif
