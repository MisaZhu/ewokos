#include <stdlib.h>
#include <unistd.h>
#include <ewoksys/wait.h>
#include <string.h>
#include <ewoksys/ipc.h>
#include <ewoksys/vfs.h>
#include <ewoksys/vdevice.h>
#include <ewoksys/syscall.h>
#include <ewoksys/klog.h>
#include <sysinfo.h>
#include <fcntl.h>
#include <sd/sd.h>
#include <sd/partition.h>
#include <fat32/fat32fs.h>
#include <stdio.h>
#include <bsp/bsp_sd.h>
#include <bsp/bsp_nvme.h>

static uint32_t _partition_start = 0;
static fat32_node_t _root_node;

/* optional NVMe backend (-n): serve the first FAT32/ESP partition found
 * on the NVMe disk through bsp_nvme instead of the SD card. */
static int _nvme_mode = 0;
static uint64_t _nvme_part_byte = 0;

static uint32_t nvme_lba_size(void) {
    uint32_t bs = bsp_nvme_get_block_size();
    return bs != 0 ? bs : SECTOR_SIZE;
}

static int nvme_read_range(uint64_t off, void* buf, uint32_t len) {
    uint32_t lba = nvme_lba_size();
    uint8_t* out = (uint8_t*)buf;
    uint8_t bounce[4096];
    if (lba < SECTOR_SIZE || lba > sizeof(bounce) || (lba & (lba - 1)) != 0)
        return -1;
    while (len > 0) {
        uint64_t slba = off / lba;
        uint32_t o = (uint32_t)(off % lba);
        if (o == 0 && len >= lba) {
            uint32_t n = len / lba;
            if (n > 0x7fffffffu) n = 0x7fffffffu;
            if (bsp_nvme_read(slba, out, n) != (int32_t)n)
                return -1;
            uint32_t bytes = n * lba;
            out += bytes; off += bytes; len -= bytes;
        } else {
            uint32_t n = lba - o;
            if (n > len) n = len;
            if (bsp_nvme_read(slba, bounce, 1) != 1)
                return -1;
            memcpy(out, bounce + o, n);
            out += n; off += n; len -= n;
        }
    }
    return 0;
}

static int nvme_write_range(uint64_t off, const void* buf, uint32_t len) {
    uint32_t lba = nvme_lba_size();
    const uint8_t* in = (const uint8_t*)buf;
    uint8_t bounce[4096];
    if (lba < SECTOR_SIZE || lba > sizeof(bounce) || (lba & (lba - 1)) != 0)
        return -1;
    while (len > 0) {
        uint64_t slba = off / lba;
        uint32_t o = (uint32_t)(off % lba);
        if (o == 0 && len >= lba) {
            uint32_t n = len / lba;
            if (n > 0x7fffffffu) n = 0x7fffffffu;
            if (bsp_nvme_write(slba, in, n) != (int32_t)n)
                return -1;
            uint32_t bytes = n * lba;
            in += bytes; off += bytes; len -= bytes;
        } else {
            uint32_t n = lba - o;
            if (n > len) n = len;
            if (bsp_nvme_read(slba, bounce, 1) != 1)
                return -1;
            memcpy(bounce + o, in, n);
            if (bsp_nvme_write(slba, bounce, 1) != 1)
                return -1;
            in += n; off += n; len -= n;
        }
    }
    return 0;
}

static int32_t fat_nvme_read_sector(int32_t sector, void* buf) {
    if (sector < 0) return -1;
    return nvme_read_range(_nvme_part_byte + (uint64_t)(uint32_t)sector * SECTOR_SIZE,
            buf, SECTOR_SIZE);
}

static int32_t fat_nvme_read_sectors(int32_t sector, void* buf, uint32_t count) {
    if (sector < 0 || count == 0) return -1;
    return nvme_read_range(_nvme_part_byte + (uint64_t)(uint32_t)sector * SECTOR_SIZE,
            buf, count * SECTOR_SIZE);
}

static int32_t fat_nvme_write_sector(int32_t sector, const void* buf) {
    if (sector < 0) return -1;
    return nvme_write_range(_nvme_part_byte + (uint64_t)(uint32_t)sector * SECTOR_SIZE,
            buf, SECTOR_SIZE);
}

static int nvme_probe_fat32(uint64_t byte_off) {
    uint8_t sec[SECTOR_SIZE];
    if (nvme_read_range(byte_off, sec, SECTOR_SIZE) != 0)
        return 0;
    if (sec[510] != 0x55 || sec[511] != 0xaa)
        return 0;
    if (sec[82] != 'F' || sec[83] != 'A' || sec[84] != 'T' ||
            sec[85] != '3' || sec[86] != '2')
        return 0;
    return 1;
}

static int find_fat32_partition_nvme(void) {
    uint32_t lba = nvme_lba_size();
    uint8_t sec[SECTOR_SIZE];
    if (nvme_read_range(lba, sec, SECTOR_SIZE) == 0 &&
            memcmp(sec, "EFI PART", 8) == 0) {
        uint64_t entry_lba = 0;
        uint32_t entry_count = 0, entry_size = 0;
        for (int i = 7; i >= 0; i--) entry_lba = (entry_lba << 8) | sec[72 + i];
        for (int i = 3; i >= 0; i--) {
            entry_count = (entry_count << 8) | sec[80 + i];
            entry_size = (entry_size << 8) | sec[84 + i];
        }
        if (entry_count != 0 && entry_count <= 256 && entry_size >= 128 &&
                entry_size <= 1024) {
            uint8_t* ents = (uint8_t*)malloc((size_t)entry_count * entry_size);
            if (ents != NULL) {
                if (nvme_read_range(entry_lba * lba, ents,
                        entry_count * entry_size) == 0) {
                    for (uint32_t i = 0; i < entry_count; i++) {
                        uint8_t* e = ents + (size_t)i * entry_size;
                        int used = 0;
                        for (int j = 0; j < 16; j++) used |= e[j];
                        if (!used) continue;
                        uint64_t first = 0;
                        for (int j = 7; j >= 0; j--) first = (first << 8) | e[32 + j];
                        if (first != 0 && nvme_probe_fat32(first * lba)) {
                            _nvme_part_byte = first * lba;
                            free(ents);
                            return 0;
                        }
                    }
                }
                free(ents);
            }
        }
    }
    /* MBR fallback: boot signature + FAT/ESP type, then verify boot sector. */
    if (nvme_read_range(0, sec, SECTOR_SIZE) == 0 &&
            sec[510] == 0x55 && sec[511] == 0xaa) {
        for (int i = 0; i < 4; i++) {
            uint8_t* e = sec + 0x1be + i * 16;
            if (e[4] != 0xef && e[4] != 0x0b && e[4] != 0x0c)
                continue;
            uint32_t start512 = 0;
            for (int j = 3; j >= 0; j--) start512 = (start512 << 8) | e[8 + j];
            if (start512 != 0 && nvme_probe_fat32((uint64_t)start512 * 512ULL)) {
                _nvme_part_byte = (uint64_t)start512 * 512ULL;
                return 0;
            }
        }
    }
    return -1;
}

static int32_t fat_sd_read_sector(int32_t sector, void* buf) {
    return (sd_read_sector(sector + (int32_t)_partition_start, buf) == SECTOR_SIZE) ? 0 : -1;
}

static int32_t fat_sd_read_sectors(int32_t sector, void* buf, uint32_t count) {
    return (sd_read_sectors(sector + (int32_t)_partition_start, buf, count) ==
            (int32_t)(count * SECTOR_SIZE)) ? 0 : -1;
}

static int32_t fat_sd_write_sector(int32_t sector, const void* buf) {
    return (sd_write_sector(sector + (int32_t)_partition_start, buf) == SECTOR_SIZE) ? 0 : -1;
}

static fat32_node_t* node_of(fsinfo_t* info) {
    fat32_node_t* node = (fat32_node_t*)(ewokos_addr_t)info->data;
    return (node == NULL) ? &_root_node : node;
}

static void set_fsinfo_stat(node_stat_t* stat, fat32_node_t* node) {
    uint32_t ctime = fat32_dt2unix(node->crt_date, node->crt_time);
    stat->atime = ctime;
    stat->ctime = ctime;
    stat->mtime = fat32_dt2unix(node->wrt_date, node->wrt_time);
    stat->gid = 0;
    stat->uid = 0;
    stat->links_count = 1;
    //FAT has no unix permissions, expose rw unless the readonly attr is set
    uint16_t perm = (node->attr & FAT32_ATTR_READ_ONLY) ? 0555 : 0777;
    stat->mode = ((node->attr & FAT32_ATTR_DIRECTORY) ? 0x4000 : 0x8000) | perm;
    stat->size = node->size;
}

static void fill_kid_info(fsinfo_t* f, fat32_node_t* node) {
    uint32_t len = strlen(node->name);
    if(len >= FS_NODE_NAME_MAX)
        len = FS_NODE_NAME_MAX - 1; //VFS names are shorter than FAT LFNs, truncate
    memset(f, 0, sizeof(fsinfo_t));
    memcpy(f->name, node->name, len);
    f->type = (node->attr & FAT32_ATTR_DIRECTORY) ? FS_TYPE_DIR : FS_TYPE_FILE;
    f->data = (ewokos_addr_t)node;
    set_fsinfo_stat(&f->stat, node);
}

#define NEW_NODES_BATCH 64

static int32_t add_nodes(fat32_t* fat, fat32_node_t* dir_node, fsinfo_t* dinfo) {
    fat32_dir_t it;
    fat32_node_t kid;

    fsinfo_t* kids = NULL;
    uint32_t kid_num = 0;
    uint32_t kid_cap = 0;

    if(fat32_diropen(fat, dir_node, &it) != 0)
        return -1;

    while(fat32_dirnext(fat, &it, &kid) == 1) {
        fat32_node_t* node = (fat32_node_t*)malloc(sizeof(fat32_node_t));
        if(node == NULL)
            break;
        memcpy(node, &kid, sizeof(fat32_node_t));

        if(kid_num >= kid_cap) { //grow geometrically, one realloc per entry is O(n^2)
            kid_cap = (kid_cap == 0) ? 16 : (kid_cap * 2);
            kids = realloc(kids, sizeof(fsinfo_t) * kid_cap);
        }
        fill_kid_info(&kids[kid_num], node);
        kid_num++;
    }
    fat32_dirclose(&it);

    if(kid_num == 0)
        return 0;

    //only preload the first level under the mount root; deeper directories
    //are expanded lazily by vfsd through FS_CMD_KIDS.
    for(uint32_t off = 0; off < kid_num; off += NEW_NODES_BATCH) {
        uint32_t n = kid_num - off;
        if(n > NEW_NODES_BATCH)
            n = NEW_NODES_BATCH;
        if(vfs_new_nodes(&kids[off], n, dinfo->node) != 0) {
            //fall back to the one-by-one path (old vfsd)
            for(uint32_t j = 0; j < n; j++)
                vfs_new_node(&kids[off+j], dinfo->node, false, false);
        }
    }
    free(kids);
    return 0;
}

static int fat32fs_mount(vdevice_t* dev, fsinfo_t* info, void* p) {
    (void)dev;
    fat32_t* fat = (fat32_t*)p;
    info->state |= FS_STATE_KIDS_LOADED;
    fat32_root_node(fat, &_root_node);
    add_nodes(fat, &_root_node, info);
    return 0;
}

static int fat32fs_create(vdevice_t* dev, int pid, fsinfo_t* info_to, fsinfo_t* info, void* p) {
    (void)dev;
    (void)pid;
    fat32_t* fat = (fat32_t*)p;
    fat32_node_t* dir_node = node_of(info_to);

    fat32_node_t* node = (fat32_node_t*)malloc(sizeof(fat32_node_t));
    if(node == NULL)
        return -1;

    int res;
    if(FS_IS_TYPE(info->type, FS_TYPE_DIR))
        res = fat32_create_dir(fat, dir_node, info->name, node);
    else
        res = fat32_create_file(fat, dir_node, info->name, node);

    if(res != 0) {
        free(node);
        return -1;
    }

    info->data = (ewokos_addr_t)node;
    set_fsinfo_stat(&info->stat, node);
    if(FS_IS_TYPE(info->type, FS_TYPE_DIR))
        info->state |= FS_STATE_KIDS_LOADED;
    return 0;
}

static int fat32fs_open(vdevice_t* dev, int fd, int from_pid, fsinfo_t* info, int oflag, void* p) {
    (void)dev;
    (void)fd;
    (void)from_pid;

    if((oflag & O_TRUNC) == 0)
        return 0;

    fat32_t* fat = (fat32_t*)p;
    fat32_node_t* node = node_of(info);
    if(node == &_root_node)
        return -1;

    if(fat32_truncate(fat, node) != 0)
        return -1;
    set_fsinfo_stat(&info->stat, node);
    return 0;
}

static int fat32fs_set(vdevice_t* dev, int from_pid, fsinfo_t* info, void* p) {
    (void)dev;
    (void)from_pid;
    fat32_t* fat = (fat32_t*)p;
    fat32_node_t* node = node_of(info);
    if(node == &_root_node)
        return -1;

    //FAT only records a readonly bit, keep the dir/archive attrs untouched
    if((info->stat.mode & 0200) == 0)
        node->attr |= FAT32_ATTR_READ_ONLY;
    else
        node->attr &= ~FAT32_ATTR_READ_ONLY;
    if(info->stat.mtime != 0)
        fat32_unix2dt(info->stat.mtime, &node->wrt_date, &node->wrt_time);
    if((node->attr & FAT32_ATTR_DIRECTORY) == 0)
        node->size = (uint32_t)info->stat.size; /* FAT32 size is 32-bit */
    return fat32_update_node(fat, node);
}

static int fat32fs_get(vdevice_t* dev, int from_pid, const char* fname, fsinfo_t* info, void* p) {
    (void)dev;
    (void)from_pid;
    fat32_t* fat = (fat32_t*)p;

    fat32_node_t* node = (fat32_node_t*)malloc(sizeof(fat32_node_t));
    if(node == NULL)
        return -1;
    if(fat32_node_by_fname(fat, fname, node) != 0) {
        free(node);
        return -1;
    }
    fill_kid_info(info, node);
    return 0;
}

static fsinfo_t* fat32fs_kids(vdevice_t* dev, fsinfo_t* info_dir, uint32_t* num, void* p) {
    (void)dev;
    fsinfo_t* ret = NULL;
    *num = 0;
    if(!FS_IS_TYPE(info_dir->type, FS_TYPE_DIR))
        return NULL;

    fat32_t* fat = (fat32_t*)p;
    fat32_node_t* dir_node = node_of(info_dir);
    fat32_dir_t it;
    fat32_node_t kid;

    if(fat32_diropen(fat, dir_node, &it) != 0)
        return NULL;

    while(fat32_dirnext(fat, &it, &kid) == 1) {
        fat32_node_t* node = (fat32_node_t*)malloc(sizeof(fat32_node_t));
        if(node == NULL)
            break;
        memcpy(node, &kid, sizeof(fat32_node_t));

        ret = realloc(ret, sizeof(fsinfo_t) * (*num + 1));
        fill_kid_info(&ret[*num], node);
        (*num)++;
    }
    fat32_dirclose(&it);
    //empty directory: non-NULL buffer with *num == 0 (NULL = failure, see vdevice.h)
    if(ret == NULL)
        ret = (fsinfo_t*)malloc(sizeof(fsinfo_t));
    return ret;
}

static int fat32fs_read(vdevice_t* dev, int fd, int from_pid, fsinfo_t* info,
        void* buf, int size, off_t offset, void* p) {
    (void)dev;
    (void)fd;
    (void)from_pid;

    fat32_t* fat = (fat32_t*)p;
    fat32_node_t* node = node_of(info);

    off_t rsize = (off_t)info->stat.size - offset;
    if(rsize < size)
        size = (int)rsize;
    if(size < 0)
        size = -1;

    if(size > 0)
        size = fat32_read(fat, node, buf, size, (int32_t)offset); /* fat32 is 32-bit */
    return size;
}

static int fat32fs_write(vdevice_t* dev, int fd, int from_pid, fsinfo_t* info,
        const void* buf, int size, off_t offset, void* p) {
    (void)dev;
    (void)fd;
    (void)from_pid;

    fat32_t* fat = (fat32_t*)p;
    fat32_node_t* node = node_of(info);
    if(node == &_root_node)
        return -1;

    size = fat32_write(fat, node, buf, size, (int32_t)offset); /* fat32 is 32-bit */
    if(size >= 0) {
        set_fsinfo_stat(&info->stat, node);
        fat32_update_node(fat, node);
    }
    return size;
}

static int fat32fs_unlink(vdevice_t* dev, fsinfo_t* info, const char* fname, void* p) {
    (void)dev;
    fat32_t* fat = (fat32_t*)p;
    int ret = FS_IS_TYPE(info->type, FS_TYPE_DIR) ? fat32_rmdir(fat, fname) : fat32_unlink(fat, fname);
    if(ret != 0)
        return -1;

    fat32_node_t* node = (fat32_node_t*)(ewokos_addr_t)info->data;
    if(node != NULL && node != &_root_node)
        free(node);
    return vfs_del_node(info->node);
}

/* locate the FAT32 partition (0x0B/0x0C) in the MBR;
 * fall back to a partition-less (superfloppy) layout. */
static int32_t find_fat32_partition(int32_t forced_index) {
    if(read_partition() == 0) {
        for(uint32_t i = 0; i < 4; i++) {
            partition_t part;
            if(partition_get(i, &part) != 0)
                continue;
            if(forced_index >= 0 && (uint32_t)forced_index != i)
                continue;
            /* An explicit index means the caller already knows which
             * partition it wants: an EFI system partition is FAT32 but
             * typed 0xEF, so the type filter must not reject it. */
            if(forced_index >= 0 ||
                    part.sys_type == 0x0B || part.sys_type == 0x0C) {
                _partition_start = part.start_sector;
                return 0;
            }
        }
        if(forced_index >= 0)
            return -1;
    }
    _partition_start = 0;
    return 0;
}

int main(int argc, char** argv) {
    int argi = 1;
    int nvme = 0;
    if(argc > 1 && strcmp(argv[1], "-n") == 0) {
        nvme = 1;
        _nvme_mode = 1;
        argi = 2;
    }
    const char* mnt_point = argc > argi ? argv[argi] : (nvme ? "/boot" : "/mnt/fat32");
    int32_t part_index = argc > argi + 1 ? atoi(argv[argi + 1]) : -1;

    if(nvme) {
        if(bsp_nvme_init() != 0) {
            slog("fat32fsd: nvme init failed!\n");
            return -1;
        }
        if(find_fat32_partition_nvme() != 0) {
            slog("fat32fsd: no fat32 partition found on nvme!\n");
            return -1;
        }
        slog("fat32fsd: nvme fat32 partition byte_off=0x%llx lba=%u\n",
                (unsigned long long)_nvme_part_byte, nvme_lba_size());
    }
    else {
        if(bsp_sd_init() != 0) {
            slog("fat32fsd: sd init failed!\n");
            return -1;
        }
        if(find_fat32_partition(part_index) != 0) {
            slog("fat32fsd: no fat32 partition found!\n");
            sd_quit();
            return -1;
        }
    }

    fat32_t fat;
    int fres = nvme ?
        fat32_init_ex(&fat, fat_nvme_read_sector, fat_nvme_read_sectors, fat_nvme_write_sector) :
        fat32_init_ex(&fat, fat_sd_read_sector, fat_sd_read_sectors, fat_sd_write_sector);
    if(fres != 0) {
        slog("fat32fsd: not a valid fat32 volume!\n");
        if(!nvme) sd_quit();
        return -1;
    }

    vdevice_t dev;
    memset(&dev, 0, sizeof(vdevice_t));
    strcpy(dev.desc, "fat32fs");
    dev.mount = fat32fs_mount;
    dev.read = fat32fs_read;
    dev.write = fat32fs_write;
    dev.create = fat32fs_create;
    dev.open = fat32fs_open;
    dev.set = fat32fs_set;
    dev.get = fat32fs_get;
    dev.kids = fat32fs_kids;
    dev.unlink = fat32fs_unlink;

    dev.extra_data = &fat;
    device_run(&dev, mnt_point, FS_TYPE_DIR, 0777, false);
    fat32_quit(&fat);
    if(!nvme)
        sd_quit();
    return 0;
}
