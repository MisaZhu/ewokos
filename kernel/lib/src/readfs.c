#include <readfs.h>
#include <stddef.h>
#include <kprintf.h>
//#include <ext2read.h>
#include <ext3read.h>

/* Platforms with a firmware-supplied ext3 boot image provide this reader.
 * Other machines leave it unresolved and continue using their normal disk. */
extern int32_t bootfs_read_block(int32_t block, void* buf)
        __attribute__((weak));
extern void bootfs_read_reset(void) __attribute__((weak));

/*
 * Boot-time rootfs file reader: probe the rootfs partition once and
 * dispatch to the matching reader.  ext3 is preferred when the partition
 * carries a usable journal; anything else keeps the legacy ext2 reader.
 */
void* read_fs(const char* fname, int32_t* sz) {
	if(bootfs_read_block != NULL) {
		if(bootfs_read_reset != NULL)
			bootfs_read_reset();
		void* boot = read_ext3_with_reader(bootfs_read_block, 0,
				fname, sz);
		if(boot != NULL)
			return boot;
	}
	void* r = read_ext3(fname, sz);
	printf("[readfs] %s -> %s sz=%d\n", fname, r ? "ok" : "NULL",
	       r ? (int)*sz : -1);
	return r;
	/*if(ext3_probe_fs() == EXT3_PROBE_EXT3)
		return read_ext3(fname, sz);
	return read_ext2(fname, sz);
    */
}
