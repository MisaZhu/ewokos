ENTRY(__entry)

base_address = DEFINED(kernel_base) ? kernel_base : 0x4000000000;

PHDRS
{
  init   PT_LOAD FLAGS(5); /* read-only, executable*/
  text   PT_LOAD FLAGS(5); /* read-only, executable*/
}

SECTIONS
{
	.init start_address : AT(start_address) ALIGN(page_align_size)
	{
	/* __entry MUST be the first byte of the image: -kernel jumps straight
	 * to the load address.  Pin boot.o's .init ahead of BSP .init helpers. */
	KEEP(*/boot.o(.init .init.*))
    KEEP(*(.init .init.*))
		*/start*.o(.text .text.*)
		*/start*.o(.rodata .rodata.*)
		*/start*.o(.data .data.*)
		*/start*.o(.bss .bss.*)
	} : init
	. = . + 0x4000;
	_svc_start_stack = .;
	_init_end = ALIGN(page_align_size);

	/*kernel will be compiled with virtual address base at 256GB*/
	PROVIDE(_kernel_start = base_address + _init_end - start_address);

	.text base_address + _init_end - 0x40000000: AT(_init_end) ALIGN(page_align_size)
	{
		KEEP(*(.text))
		*(.text)
	} : text
	. = ALIGN(page_align_size);

	.data : { /** data segment */
		*(.data*)
	}
	. = ALIGN(page_align_size);

	_bss_start = .;
	.bss : 
	{ 
		*(.bss*)
	}
	. = ALIGN(page_align_size);
	_bss_end = .;

	. = . + 0x4000;
	_irq_stack = .;

	. = . + 0x4000;
	_abt_stack = .;

	. = . + 0x4000;
	_undef_stack = .;

	. = . + 0x4000;
	_svc_stack = .;
	PROVIDE(_kernel_sp = .);

	/* AP entry stack: all APs enter on ONE shared static 16K stack
	 * (_ap_boot_stack); bring-up is serialized by the boot core's actived
	 * wait, and each AP hands off to a per-core SVC stack kmalloc'd at
	 * runtime for the ACTUAL probed core count (kernel.c _core_svc_stacks)
	 * once the full kernel VM is active.  Reserve the slot INSIDE the
	 * image: past _kernel_end the kernel places the vsyscall page (mapped
	 * Device in kernel_vm, so AP stack writes made through the cacheable
	 * boot alias read back as 0 after the VM switch) and the kernel
	 * page-table pool. */
	. = . + 0x4000;
	_ap_boot_stack = .;

	. = ALIGN(page_align_size);
	PROVIDE(_kernel_end = .);
}
