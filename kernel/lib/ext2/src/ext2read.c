#include "ext2head.h"
#include "ext2read.h"
#include <kstring.h>
#include <mm/kmalloc.h>
#include <dev/sd.h>
#include <stddef.h>
#include "partition.h"

#define SECTOR_SIZE     512

static partition_t _partition;
static uint32_t _ext2_block_size = EXT2_DEFAULT_BLOCK_SIZE;

static int32_t ext2_validate_super(ext2_t* ext2) {
    const uint32_t allowed_compat =
        EXT3_FEATURE_COMPAT_HAS_JOURNAL | EXT2_FEATURE_COMPAT_EXT_ATTR |
        EXT2_FEATURE_COMPAT_RESIZE_INODE | EXT2_FEATURE_COMPAT_DIR_INDEX |
        EXT4_FEATURE_COMPAT_SPARSE_SUPER2 | EXT4_FEATURE_COMPAT_STABLE_INODES |
        EXT4_FEATURE_COMPAT_ORPHAN_FILE;
    const uint32_t allowed_incompat =
        EXT2_FEATURE_INCOMPAT_FILETYPE | EXT3_FEATURE_INCOMPAT_RECOVER |
        EXT4_FEATURE_INCOMPAT_EXTENTS | EXT4_FEATURE_INCOMPAT_64BIT |
        EXT4_FEATURE_INCOMPAT_FLEX_BG | EXT4_FEATURE_INCOMPAT_CSUM_SEED;
    const uint32_t allowed_ro =
        EXT2_FEATURE_RO_COMPAT_SPARSE_SUPER | EXT2_FEATURE_RO_COMPAT_LARGE_FILE |
        EXT4_FEATURE_RO_COMPAT_HUGE_FILE | EXT4_FEATURE_RO_COMPAT_DIR_NLINK |
        EXT4_FEATURE_RO_COMPAT_EXTRA_ISIZE | EXT4_FEATURE_RO_COMPAT_METADATA_CSUM;

    if(ext2->super.s_magic != EXT2_SUPER_MAGIC)
        return -1;
    uint32_t block_size = ext2_block_size(ext2);
    if(block_size != 1024 && block_size != 2048 && block_size != 4096)
        return -1;
    if(ext2_inode_size(ext2) < sizeof(INODE))
        return -1;
    ext2->has_64bit = (ext2->super.s_feature_incompat & EXT4_FEATURE_INCOMPAT_64BIT) != 0;
    ext2->has_extents = (ext2->super.s_feature_incompat & EXT4_FEATURE_INCOMPAT_EXTENTS) != 0;
    ext2->desc_size = ext2->has_64bit ? 64u : 32u;
    if(ext2->has_64bit && ext2->super.s_desc_size != 64)
        return -1;
    if(!ext2->has_64bit && ext2->super.s_desc_size != 0 && ext2->super.s_desc_size != 32)
        return -1;
    if((ext2->super.s_feature_incompat & ~allowed_incompat) != 0 ||
            (ext2->super.s_feature_ro_compat & ~allowed_ro) != 0 ||
            (ext2->super.s_feature_compat & ~allowed_compat) != 0)
        return -1;
    return 0;
}

/*
 * Some kernel BSPs only provide the legacy single-sector SD interface.
 * Treat multi-block read as an optional optimization and fall back cleanly
 * when the platform does not implement it.
 */
extern int32_t sd_dev_read_blocks(int32_t sector, void* buf, uint32_t count)
        __attribute__((weak));

static int32_t sd_read_sector(int32_t sector, void* buf) {
    for (int32_t retry = 0; retry < 8; ++retry) {
        if (sd_dev_read(sector) != 0) {
            continue;
        }
        if (sd_dev_read_done(buf) == 0) {
            return 0;
        }
    }
    return -1;
}

static int32_t sd_read_sectors(int32_t sector, void* buf, uint32_t count) {
        if(count == 0)
                return 0;

        if(sd_dev_read_blocks != NULL) {
                for (int32_t retry = 0; retry < 4; ++retry) {
                        if (sd_dev_read_blocks(sector, buf, count) == 0) {
                                return 0;
                        }
                }
        }

        return -1;
}

static int32_t sd_read(int32_t block, void* buf) {
    int32_t n = (int32_t)(_ext2_block_size / SECTOR_SIZE);
    int32_t sector = block * n + _partition.start_sector;

        if(sd_read_sectors(sector, buf, (uint32_t)n) == 0)
                return 0;

        char* p = (char*)buf;
        while(n > 0) {
                if(sd_read_sector(sector, p) != 0) {
                        return -1;
                }
                sector++;
                p += 512;
                n--;
        }
        return 0;
}

#define PARTITION_MAX 4
static partition_t _partitions[PARTITION_MAX];

int32_t read_partition(void) {
    uint8_t sector[512];
    if(sd_read_sector(0, sector) != 0)
        return -1;
    //check magic 
    if(sector[510] != 0x55 || sector[511] != 0xAA) 
        return -1;
    uint8_t* p = sector + 0x1BE;
    for(int32_t i=0; i<PARTITION_MAX; i++) {
        memcpy(&_partitions[i], p, sizeof(partition_t));
        p += sizeof(partition_t);
//		printf("partition %d: start_sector: %d\n", i, _partitions[i].start_sector);
    }

    return 0;
}

int32_t partition_get(uint32_t id, partition_t* p) {
    if(id >= PARTITION_MAX)
        return -1;
    memcpy(p, &_partitions[id], sizeof(partition_t));
    return 0;
}

#define SHORT_NAME_MAX 64

static inline int32_t get_gd_index_by_ino(ext2_t* ext2, uint32_t ino) {
    return (ino-1) / ext2->super.s_inodes_per_group;
}

static inline int32_t get_ino_in_group(ext2_t* ext2, uint32_t ino, int32_t index) {
    return ino - (index * ext2->super.s_inodes_per_group);
}

static inline int32_t get_gd_index_by_block(ext2_t* ext2, uint32_t block) {
    return (int32_t)((block - ext2->super.s_first_data_block) / ext2->super.s_blocks_per_group);
}

static int32_t ext2_ext_map(ext2_t* ext2, INODE* node, uint32_t lbk, int32_t* blk) {
    char buf[EXT2_MAX_BLOCK_SIZE];
    const char* base = (const char*)node->i_block;
    uint32_t cap = 4;
    uint32_t block_max = (ext2_block_size(ext2) - (uint32_t)sizeof(EXT4_EXT_HEADER) - 4u) /
        (uint32_t)sizeof(EXT4_EXTENT);
    for(int level = 0; level < 8; level++) {
        const EXT4_EXT_HEADER* h = (const EXT4_EXT_HEADER*)base;
        if(h->eh_magic != EXT4_EXT_MAGIC || h->eh_depth > 5 ||
                h->eh_entries > h->eh_max || h->eh_max > cap)
            return -1;
        if(h->eh_depth == 0) {
            const EXT4_EXTENT* ex = (const EXT4_EXTENT*)(base + sizeof(EXT4_EXT_HEADER));
            for(uint32_t i = 0; i < h->eh_entries; i++) {
                if(ex[i].ee_len == 0)
                    continue;
                uint32_t len = ext2_extent_actual_len(ex[i].ee_len);
                if(lbk >= ex[i].ee_block && (uint64_t)lbk < (uint64_t)ex[i].ee_block + len) {
                    if(ex[i].ee_len > EXT4_EXT_UNINIT_FLAG) {
                        *blk = 0; /* unwritten extent reads as zeroes */
                        return 0;
                    }
                    uint64_t phys = ((uint64_t)ex[i].ee_start_hi << 32) | ex[i].ee_start;
                    phys += (uint64_t)(lbk - ex[i].ee_block);
                    if(phys > 0x7FFFFFFFULL)
                        return -1;
                    *blk = (int32_t)phys;
                    return 0;
                }
            }
            *blk = 0;
            return 0;
        }
        if(h->eh_entries == 0) {
            *blk = 0;
            return 0;
        }
        const EXT4_EXTENT_IDX* ix = (const EXT4_EXTENT_IDX*)(base + sizeof(EXT4_EXT_HEADER));
        int pick = -1;
        for(uint32_t i = 0; i < h->eh_entries; i++) {
            if(ix[i].ei_block <= lbk)
                pick = (int)i;
            else
                break;
        }
        if(pick < 0)
            pick = 0;
        uint64_t child = ((uint64_t)ix[pick].ei_leaf_hi << 32) | ix[pick].ei_leaf;
        if(child == 0 || child > 0x7FFFFFFFULL)
            return -1;
        if(ext2->read_block((int32_t)child, buf) != 0)
            return -1;
        base = buf;
        cap = block_max;
    }
    return -1;
}

static int32_t ext2_get_block(ext2_t* ext2, INODE* node, uint32_t lbk, int32_t* blk) {
    uint32_t entries = ext2_indirect_entries(ext2);
    uint32_t ptr[EXT2_MAX_BLOCK_SIZE / sizeof(uint32_t)];
    *blk = 0;
    if(node->i_flags & EXT4_EXTENTS_FL)
        return ext2_ext_map(ext2, node, lbk, blk);
    if(lbk < 12) {
        *blk = (int32_t)node->i_block[lbk];
        return 0;
    }
    uint32_t idx = lbk - 12;
    if(idx < entries) {
        if(node->i_block[12] == 0)
            return 0;
        if(ext2->read_block((int32_t)node->i_block[12], ptr) != 0)
            return -1;
        *blk = (int32_t)ptr[idx];
        return 0;
    }
    idx -= entries;
    if((uint64_t)idx < (uint64_t)entries * entries) {
        uint32_t i1 = idx / entries, i2 = idx % entries;
        if(node->i_block[13] == 0)
            return 0;
        if(ext2->read_block((int32_t)node->i_block[13], ptr) != 0)
            return -1;
        uint32_t b1 = ptr[i1];
        if(b1 == 0)
            return 0;
        if(ext2->read_block((int32_t)b1, ptr) != 0)
            return -1;
        *blk = (int32_t)ptr[i2];
        return 0;
    }
    idx -= entries * entries;
    if((uint64_t)idx < (uint64_t)entries * entries * entries) {
        uint32_t i1 = idx / (entries * entries);
        uint32_t rem = idx % (entries * entries);
        uint32_t i2 = rem / entries, i3 = rem % entries;
        if(node->i_block[14] == 0)
            return 0;
        if(ext2->read_block((int32_t)node->i_block[14], ptr) != 0)
            return -1;
        uint32_t b1 = ptr[i1];
        if(b1 == 0)
            return 0;
        if(ext2->read_block((int32_t)b1, ptr) != 0)
            return -1;
        uint32_t b2 = ptr[i2];
        if(b2 == 0)
            return 0;
        if(ext2->read_block((int32_t)b2, ptr) != 0)
            return -1;
        *blk = (int32_t)ptr[i3];
        return 0;
    }
    return -1;
}

static int32_t ext2_read(ext2_t* ext2, INODE* node, char *buf, int32_t nbytes, int32_t offset) {
    int32_t count_read = 0;
    char *cq = buf;
    int32_t avil = (int32_t)node->i_size - offset;
    int32_t blk = 0, lbk = 0, start_byte = 0, remain = 0;
    uint32_t block_size = ext2_block_size(ext2);

    if(offset < 0 || avil <= 0 || nbytes <= 0)
        return 0;
    lbk = (uint32_t)offset / block_size;
    start_byte = (int32_t)((uint32_t)offset % block_size);
    if(nbytes > ((int32_t)block_size - start_byte))
        nbytes = (int32_t)block_size - start_byte;
    if(nbytes > avil)
        nbytes = avil;
    if(ext2_get_block(ext2, node, (uint32_t)lbk, &blk) != 0)
        return -1;

    char readbuf[EXT2_MAX_BLOCK_SIZE];
    if(blk == 0) {
        memset(readbuf, 0, block_size);
    }
    else if(ext2->read_block(blk, readbuf) != 0) {
        return -1;
    }
    memcpy(cq, readbuf + start_byte, (size_t)nbytes);
    count_read = nbytes;
    (void)remain;
    return count_read;
}

static INODE* get_node_by_ino(ext2_t* ext2, uint32_t ino, char* buf) {
    if(ino == 0 || ino > ext2->super.s_inodes_count)
        return NULL;
    uint32_t bgid = get_gd_index_by_ino(ext2, ino);
    if(bgid >= (uint32_t)ext2->group_num)
        return NULL;
    ino = get_ino_in_group(ext2, ino, (int32_t)bgid);
    uint32_t inode_size = ext2_inode_size(ext2);
    uint32_t inodes_per_block = ext2_block_size(ext2) / inode_size;
    uint32_t offset = (ino - 1) % inodes_per_block;
    uint64_t blk64 = ext2_gd_inode_table(ext2, &ext2->gds[bgid]) +
        ((ino - 1) / inodes_per_block);
    if(blk64 > 0x7FFFFFFFULL)
        return NULL;
    if(ext2->read_block((int32_t)blk64, buf) != 0)
        return NULL;
    return (INODE *)(buf + (offset * inode_size));
}

static uint32_t search(ext2_t* ext2, INODE *ip, const char *name) {
    char *cp;
    DIR  *dp;
    uint32_t block_size = ext2_block_size(ext2);
    char buf[EXT2_MAX_BLOCK_SIZE];
    uint32_t blocks = (ip->i_size + block_size - 1) / block_size;

    for(uint32_t lbk = 0; lbk < blocks; lbk++) {
        int32_t blk = 0;
        if(ext2_get_block(ext2, ip, lbk, &blk) != 0 || blk == 0)
            continue;
        if(ext2->read_block(blk, buf) != 0)
            continue;
        dp = (DIR *)buf;
        cp = buf;
        while(cp < (buf + block_size)) {
            if(dp->name_len == 0 || dp->rec_len < 12 ||
                    (cp + dp->rec_len) > (buf + block_size))
                break;
            if(strlen(name) == dp->name_len &&
                    memcmp(dp->name, (void*)name, dp->name_len) == 0)
                return dp->inode;
            cp += dp->rec_len;
            dp = (DIR *)cp;
        }
    }
    return 0;
}

#define MAX_DIR_DEPTH 32
static int32_t split_fname(const char* filename, char* name[]) {
    int32_t u, depth;
    depth = 0;

    char hold[SHORT_NAME_MAX];
    while(1) {
        u = 0;
        if(*filename == '/') filename++; //skip '/'

        while(*filename != '/') {
            hold[u] = *filename;
            u++;
            filename++;
            if(*filename == 0 || u >= (SHORT_NAME_MAX-1))
                break;
        }
        hold[u] = 0;
        if(u > 0) {
            name[depth] = (char*)kmalloc(u+1);
            strcpy(name[depth], hold);
        }
        depth++;
        if(depth >= MAX_DIR_DEPTH)
            break;
        if(*filename != 0)
            filename++;
        else
            break;
    }
    return depth;
}

static uint32_t ext2_ino_by_fname(ext2_t* ext2, const char* filename) {
    char buf[EXT2_MAX_BLOCK_SIZE];
    int32_t depth, i;
    uint32_t ino;
    char* name[MAX_DIR_DEPTH];
    INODE *ip;

    if(strcmp(filename, "/") == 0)
        return 2; //ino 2 for root;
    depth = split_fname(filename, name);

    ino = 2;
    ip = get_node_by_ino(ext2, ino, buf);
    if(ip != NULL) {
        for (i=0; i<depth; i++) {
            ino = search(ext2, ip, name[i]);
            if (ino == 0) {
                break;
            }
            ip = get_node_by_ino(ext2, ino, buf);
            if(ip == NULL) {
                ino = 0;
                break;
            }
        }
    }
    for (i=0; i<depth; i++) {
        kfree(name[i]);
    }
    return ino;
}

static int32_t ext2_node_by_ino(ext2_t* ext2, uint32_t ino, INODE* node) {
    char buf[EXT2_MAX_BLOCK_SIZE];
    INODE* p = get_node_by_ino(ext2, ino, buf);
    if(p == NULL)
        return -1;
    memcpy(node, p, sizeof(INODE));
    return 0;
}

static inline int32_t get_gd_num(ext2_t* ext2) {
    uint64_t count = ext2_blocks_count(ext2) - ext2->super.s_first_data_block;
    int32_t ret = (int32_t)(count / ext2->super.s_blocks_per_group);
    if((count % ext2->super.s_blocks_per_group) != 0)
        ret++;
    return ret;
}

static int32_t get_gds(ext2_t* ext2) {
    uint32_t gd_size = ext2->desc_size ? ext2->desc_size : 32u;
    uint32_t block_size = ext2_block_size(ext2);
    uint32_t gdt_block = ext2_gdt_start_block(ext2);
    ext2->group_num = get_gd_num(ext2);
    if(ext2->group_num <= 0)
        return -1;
    ext2->gds = (GD*)kmalloc(sizeof(GD) * (uint32_t)ext2->group_num);
    if (ext2->gds == NULL) {
        return -1;
    }

    uint32_t gd_num = block_size / gd_size;
    int32_t index = 0;
    while(1) {
        char buf[EXT2_MAX_BLOCK_SIZE];
        if (ext2->read_block((int32_t)gdt_block, buf) != 0) {
            return -1;
        }
        for(uint32_t j=0; j<gd_num; j++) {
            memset(&ext2->gds[index], 0, sizeof(GD));
            memcpy(&ext2->gds[index], buf+(j*gd_size), gd_size);
            index++;
            if(index >= ext2->group_num)
                return 0;
        }
        gdt_block++;
    }
    return 0;
}

static int32_t ext2_init(ext2_t* ext2, read_block_func_t read_block) {
    memset(&_partition, 0, sizeof(partition_t));
    _partition.start_sector = get_rootfs_entry(sd_read_sector);

    char buf[EXT2_MAX_BLOCK_SIZE];
    ext2->read_block = read_block;
    _ext2_block_size = EXT2_DEFAULT_BLOCK_SIZE;

    if (ext2->read_block(1, buf) != 0) {
        return -1;
    }
    memcpy(&ext2->super, buf, sizeof(SUPER));
    if (ext2_validate_super(ext2) != 0) {
        return -1;
    }
    _ext2_block_size = ext2_block_size(ext2);
    if (get_gds(ext2) != 0) {
        return -1;
    }

    return 0;
}

static void ext2_quit(ext2_t* ext2) {
    kfree(ext2->gds);
}

static void* ext2_readfile(ext2_t* ext2, const char* fname, int32_t* size) {
    void* ret = NULL;	
    uint32_t block_size = ext2_block_size(ext2);
    if(size != NULL)
        *size = -1;

    uint32_t ino = ext2_ino_by_fname(ext2, fname);
    if(ino > 0) {
        INODE inode;
        if(ext2_node_by_ino(ext2, ino, &inode) != 0) {
            return ret;
        }

        char *data = (char*)kmalloc(inode.i_size+1); //one more byte for string end.
        if(data != NULL) {
            ret = data;
            uint32_t rd = 0;
            while(1) {
                int sz = ext2_read(ext2, &inode, data, (int32_t)block_size, rd);
                if(sz <= 0 || rd >= inode.i_size)
                    break;
                data += sz;
                rd += sz;
            }
            if(size != NULL) {
                ((char*)ret)[rd] = 0;
                *size = rd;
            }
        }
    }
    return ret;
}

void* sd_read_ext2(const char* fname, int32_t* size) {
    ext2_t ext2;
    if (ext2_init(&ext2, sd_read) != 0) {
        if (size != NULL) {
            *size = -1;
        }
        return NULL;
    }
    void* ret = ext2_readfile(&ext2, fname, size);
    ext2_quit(&ext2);
    return ret;
}
