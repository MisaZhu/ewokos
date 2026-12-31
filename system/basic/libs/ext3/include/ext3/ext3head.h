#ifndef EXT3_FS_HEAD_H
#define EXT3_FS_HEAD_H

#include <stdint.h>
#include <stddef.h>

/*
 * ext2/ext3/ext4 on-disk structures.
 *
 * ext4 is an extension of ext3: the superblock grows into the reserved
 * area, group descriptors grow to 64 bytes (64bit feature), file data is
 * mapped by an extent tree (EXT4_EXTENTS_FL) and metadata blocks carry
 * crc32c checksums (METADATA_CSUM).  Everything below follows the layout
 * used by Linux ext4 / e2fsprogs so images are interchangeable.
 */

#define EXT3_FT_FILE 1
#define EXT3_FT_DIR  2

/* i_mode file-type bits (what external ext2/ext3 tools/OSes look at;
 * the in-tree rebuild only reads the dirent file_type byte. */
#define EXT3_S_IFMT  0xF000
#define EXT3_S_IFREG 0x8000
#define EXT3_S_IFDIR 0x4000

#define EXT3_SUPER_MAGIC 0xEF53

/* compatible features (safe to ignore) */
#define EXT3_FEATURE_COMPAT_DIR_PREALLOC  0x0001
#define EXT3_FEATURE_COMPAT_IMAGIC_INODES 0x0002
#define EXT3_FEATURE_COMPAT_HAS_JOURNAL   0x0004
#define EXT2_FEATURE_COMPAT_EXT_ATTR      0x0008
#define EXT2_FEATURE_COMPAT_RESIZE_INODE  0x0010
#define EXT2_FEATURE_COMPAT_DIR_INDEX     0x0020
#define EXT3_FEATURE_COMPAT_LAZY_BG       0x0040
#define EXT4_FEATURE_COMPAT_SPARSE_SUPER2 0x0200
#define EXT4_FEATURE_COMPAT_FAST_COMMIT   0x0400
#define EXT4_FEATURE_COMPAT_STABLE_INODES 0x0800
#define EXT4_FEATURE_COMPAT_ORPHAN_FILE   0x1000

/* incompatible features (must understand to mount) */
#define EXT2_FEATURE_INCOMPAT_COMPRESSION 0x0001
#define EXT2_FEATURE_INCOMPAT_FILETYPE    0x0002
#define EXT3_FEATURE_INCOMPAT_RECOVER     0x0004
#define EXT3_FEATURE_INCOMPAT_JOURNAL_DEV 0x0008
#define EXT2_FEATURE_INCOMPAT_META_BG     0x0010
#define EXT4_FEATURE_INCOMPAT_EXTENTS     0x0040
#define EXT4_FEATURE_INCOMPAT_64BIT       0x0080
#define EXT4_FEATURE_INCOMPAT_MMP         0x0100
#define EXT4_FEATURE_INCOMPAT_FLEX_BG     0x0200
#define EXT4_FEATURE_INCOMPAT_EA_INODE    0x0400
#define EXT4_FEATURE_INCOMPAT_DIRDATA     0x1000
#define EXT4_FEATURE_INCOMPAT_CSUM_SEED   0x2000
#define EXT4_FEATURE_INCOMPAT_LARGEDIR    0x4000
#define EXT4_FEATURE_INCOMPAT_INLINE_DATA 0x8000
#define EXT4_FEATURE_INCOMPAT_ENCRYPT     0x10000
#define EXT4_FEATURE_INCOMPAT_CASEFOLD    0x20000

/* readonly-compatible features */
#define EXT2_FEATURE_RO_COMPAT_SPARSE_SUPER 0x0001
#define EXT2_FEATURE_RO_COMPAT_LARGE_FILE   0x0002
#define EXT4_FEATURE_RO_COMPAT_HUGE_FILE    0x0008
#define EXT4_FEATURE_RO_COMPAT_GDT_CSUM     0x0010
#define EXT4_FEATURE_RO_COMPAT_DIR_NLINK    0x0020
#define EXT4_FEATURE_RO_COMPAT_EXTRA_ISIZE  0x0040
#define EXT4_FEATURE_RO_COMPAT_QUOTA        0x0100
#define EXT4_FEATURE_RO_COMPAT_BIGALLOC     0x0200
#define EXT4_FEATURE_RO_COMPAT_METADATA_CSUM 0x0400
#define EXT4_FEATURE_RO_COMPAT_READONLY     0x1000
#define EXT4_FEATURE_RO_COMPAT_PROJECT      0x2000
#define EXT4_FEATURE_RO_COMPAT_SHARED_BLOCKS 0x4000
#define EXT4_FEATURE_RO_COMPAT_VERITY       0x8000
#define EXT4_FEATURE_RO_COMPAT_ORPHAN_PRESENT 0x10000

/* inode flags */
#define EXT4_EXTENTS_FL   0x00080000
#define EXT4_HUGE_FILE_FL 0x00040000

/* group descriptor flags */
#define EXT2_BG_INODE_UNINIT 0x0001
#define EXT2_BG_BLOCK_UNINIT 0x0002
#define EXT2_BG_INODE_ZEROED 0x0004

/* extent tree on-disk format (all fields little endian like the rest) */
#define EXT4_EXT_MAGIC 0xF30A
#define EXT4_EXT_ROOT_INODE_MAX 4
#define EXT4_EXT_INIT_MAX_LEN (1U << 15)
#define EXT4_EXT_UNINIT_FLAG 0x8000

typedef struct __attribute__((packed)) ext4_extent_header {
	uint16_t	eh_magic;
	uint16_t	eh_entries;
	uint16_t	eh_max;
	uint16_t	eh_depth;
	uint32_t	eh_generation;
} EXT4_EXT_HEADER;

typedef struct __attribute__((packed)) ext4_extent {
	uint32_t	ee_block;
	uint16_t	ee_len;
	uint16_t	ee_start_hi;
	uint32_t	ee_start;
} EXT4_EXTENT;

typedef struct __attribute__((packed)) ext4_extent_idx {
	uint32_t	ei_block;
	uint32_t	ei_leaf;
	uint16_t	ei_leaf_hi;
	uint16_t	ei_unused;
} EXT4_EXTENT_IDX;

_Static_assert(sizeof(EXT4_EXT_HEADER) == 12, "extent header layout");
_Static_assert(sizeof(EXT4_EXTENT) == 12, "extent layout");
_Static_assert(sizeof(EXT4_EXTENT_IDX) == 12, "extent index layout");

/* ext4 directory entry tail (present when METADATA_CSUM is set) */
#define EXT4_DIRENT_TAIL_LEN 12
#define EXT4_DIRENT_TAIL_FT  0xDE

/* s_state values */
#define EXT2_VALID_FS 1
#define EXT2_ERROR_FS 2

typedef struct ext3_super_block {
	uint32_t	s_inodes_count;		/* Inodes count */
	uint32_t	s_blocks_count;		/* Blocks count */
	uint32_t	s_r_blocks_count;	/* Reserved blocks count */
	uint32_t	s_free_blocks_count;	/* Free blocks count */
	uint32_t	s_free_inodes_count;	/* Free inodes count */
	uint32_t	s_first_data_block;	/* First Data Block */
	uint32_t	s_log_block_size;	/* Block size */
	uint32_t	s_log_frag_size;	/* Fragment size */
	uint32_t	s_blocks_per_group;	/* # Blocks per group */
	uint32_t	s_frags_per_group;	/* # Fragments per group */
	uint32_t	s_inodes_per_group;	/* # Inodes per group */
	uint32_t	s_mtime;		/* Mount time */
	uint32_t	s_wtime;		/* Write time */
	uint16_t	s_mnt_count;		/* Mount count */
	uint16_t	s_max_mnt_count;	/* Maximal mount count */
	uint16_t	s_magic;		/* Magic signature */
	uint16_t	s_state;		/* File system state */
	uint16_t	s_errors;		/* Behaviour when detecting errors */
	uint16_t	s_minor_rev_level; 	/* minor revision level */
	uint32_t	s_lastcheck;		/* time of last check */
	uint32_t	s_checkinterval;	/* max. time between checks */
	uint32_t	s_creator_os;		/* OS */
	uint32_t	s_rev_level;		/* Revision level */
	uint16_t	s_def_resuid;		/* Default uid for reserved blocks */
	uint16_t	s_def_resgid;		/* Default gid for reserved blocks */
	uint32_t	s_first_ino; 		/* First non-reserved inode */
	uint16_t	s_inode_size; 		/* size of inode structure */
	uint16_t	s_block_group_nr; 	/* block group # of this superblock */
	uint32_t	s_feature_compat; 	/* compatible feature set */
	uint32_t	s_feature_incompat; 	/* incompatible feature set */
	uint32_t	s_feature_ro_compat; 	/* readonly-compatible feature set */
	uint8_t	s_uuid[16];		/* 128-bit uuid for volume */
	char	s_volume_name[16]; 	/* volume name */
	char	s_last_mounted[64]; 	/* directory where last mounted */
	uint32_t	s_algorithm_usage_bitmap;	/* 200 */
	uint8_t	s_prealloc_blocks;		/* 204 */
	uint8_t	s_prealloc_dir_blocks;		/* 205 */
	uint16_t	s_reserved_gdt_blocks;		/* 206 */
	uint8_t	s_journal_uuid[16];		/* 208: uuid of journal superblock */
	uint32_t	s_journal_inum;			/* 224: journal inode number */
	uint32_t	s_journal_dev;			/* 228: journal device (external) */
	uint32_t	s_last_orphan;			/* 232: start of orphan list */
	uint32_t	s_hash_seed[4];			/* 236 */
	uint8_t	s_def_hash_version;		/* 252 */
	uint8_t	s_jnl_backup_type;		/* 253 */
	uint16_t	s_desc_size;			/* 254: group desc size */
	uint32_t	s_default_mount_opts;		/* 256 */
	uint32_t	s_first_meta_bg;		/* 260 */
	/* ext4 fields inside what ext2/ext3 called s_reserved[] */
	uint32_t	s_mkfs_time;			/* 264 */
	uint32_t	s_jnl_blocks[17];		/* 268..335: journal inode backup */
	uint32_t	s_blocks_count_hi;		/* 336 */
	uint32_t	s_r_blocks_count_hi;		/* 340 */
	uint32_t	s_free_blocks_hi;		/* 344 */
	uint16_t	s_min_extra_isize;		/* 348 */
	uint16_t	s_want_extra_isize;		/* 350 */
	uint32_t	s_flags;			/* 352 */
	uint16_t	s_raid_stride;			/* 356 */
	uint16_t	s_mmp_update_interval;		/* 358 */
	uint64_t	s_mmp_block;			/* 360 */
	uint32_t	s_raid_stripe_width;		/* 368 */
	uint8_t	s_log_groups_per_flex;		/* 372 */
	uint8_t	s_checksum_type;		/* 373 */
	uint8_t	s_encryption_level;		/* 374 */
	uint8_t	s_reserved_pad;			/* 375 */
	uint64_t	s_kbytes_written;		/* 376 */
	uint32_t	s_snapshot_inum;		/* 384 */
	uint32_t	s_snapshot_id;			/* 388 */
	uint64_t	s_snapshot_r_blocks_count;	/* 392 */
	uint32_t	s_snapshot_list;		/* 400 */
	uint32_t	s_error_count;			/* 404 */
	uint32_t	s_first_error_time;		/* 408 */
	uint32_t	s_first_error_ino;		/* 412 */
	uint64_t	s_first_error_block;		/* 416 */
	uint8_t	s_first_error_func[32];		/* 424 */
	uint32_t	s_first_error_line;		/* 456 */
	uint32_t	s_last_error_time;		/* 460 */
	uint32_t	s_last_error_ino;		/* 464 */
	uint32_t	s_last_error_line;		/* 468 */
	uint64_t	s_last_error_block;		/* 472 */
	uint8_t	s_last_error_func[32];		/* 480 */
	uint8_t	s_mount_opts[64];		/* 512 */
	uint32_t	s_usr_quota_inum;		/* 576 */
	uint32_t	s_grp_quota_inum;		/* 580 */
	uint32_t	s_overhead_clusters;		/* 584 */
	uint32_t	s_backup_bgs[2];		/* 588 */
	uint8_t	s_encrypt_algos[4];		/* 596 */
	uint8_t	s_encrypt_pw_salt[16];		/* 600 */
	uint32_t	s_lpf_ino;			/* 616 */
	uint32_t	s_prj_quota_inum;		/* 620 */
	uint32_t	s_checksum_seed;		/* 624 */
	uint8_t	s_wtime_hi;			/* 628 */
	uint8_t	s_mtime_hi;			/* 629 */
	uint8_t	s_mkfs_time_hi;			/* 630 */
	uint8_t	s_lastcheck_hi;			/* 631 */
	uint8_t	s_first_error_time_hi;		/* 632 */
	uint8_t	s_last_error_time_hi;		/* 633 */
	uint8_t	s_first_error_errcode;		/* 634 */
	uint8_t	s_last_error_errcode;		/* 635 */
	uint16_t	s_encoding;			/* 636 */
	uint16_t	s_encoding_flags;		/* 638 */
	uint32_t	s_orphan_file_inum;		/* 640 */
	uint32_t	s_reserved[94];			/* 644..1019 */
	uint32_t	s_checksum;			/* 1020 */
} EXT3_SUPER;

_Static_assert(sizeof(EXT3_SUPER) == 1024, "ext4 superblock layout");
_Static_assert(offsetof(EXT3_SUPER, s_blocks_count_hi) == 336, "super blocks_count_hi");
_Static_assert(offsetof(EXT3_SUPER, s_checksum_seed) == 624, "super checksum_seed");
_Static_assert(offsetof(EXT3_SUPER, s_orphan_file_inum) == 640, "super orphan_file_inum");
_Static_assert(offsetof(EXT3_SUPER, s_checksum) == 1020, "super checksum");

typedef struct ext3_group_desc {
	uint32_t	bg_block_bitmap;	/* Blocks bitmap block */
	uint32_t	bg_inode_bitmap;	/* Inodes bitmap block */
	uint32_t	bg_inode_table;		/* Inodes table block */
	uint16_t	bg_free_blocks_count;	/* Free blocks count */
	uint16_t	bg_free_inodes_count;	/* Free inodes count */
	uint16_t	bg_used_dirs_count;	/* Directories count */
	uint16_t	bg_flags;		/* INODE_UNINIT / BLOCK_UNINIT ... */
	uint32_t	bg_exclude_bitmap_lo;
	uint16_t	bg_block_bitmap_csum_lo;
	uint16_t	bg_inode_bitmap_csum_lo;
	uint16_t	bg_itable_unused;
	uint16_t	bg_checksum;
	/* ext4 64-byte descriptor extension (64bit feature) */
	uint32_t	bg_block_bitmap_hi;
	uint32_t	bg_inode_bitmap_hi;
	uint32_t	bg_inode_table_hi;
	uint16_t	bg_free_blocks_count_hi;
	uint16_t	bg_free_inodes_count_hi;
	uint16_t	bg_used_dirs_count_hi;
	uint16_t	bg_itable_unused_hi;
	uint32_t	bg_exclude_bitmap_hi;
	uint16_t	bg_block_bitmap_csum_hi;
	uint16_t	bg_inode_bitmap_csum_hi;
	uint32_t	bg_reserved;
} EXT3_GD;

_Static_assert(sizeof(EXT3_GD) == 64, "ext4 group descriptor layout");
_Static_assert(offsetof(EXT3_GD, bg_checksum) == 30, "gd checksum offset");
_Static_assert(offsetof(EXT3_GD, bg_block_bitmap_csum_hi) == 56, "gd block csum hi");
_Static_assert(offsetof(EXT3_GD, bg_inode_bitmap_csum_hi) == 58, "gd inode csum hi");

typedef struct ext3_inode {
	uint16_t	i_mode;		/* File mode */
	uint16_t	i_uid;		/* Owner Uid */
	uint32_t	i_size;		/* Size in bytes */
	uint32_t	i_atime;	/* Access time */
	uint32_t	i_ctime;	/* Creation time */
	uint32_t	i_mtime;	/* Modification time */
	uint32_t	i_dtime;	/* Deletion Time */
	uint16_t	i_gid;		/* Group Id */
	uint16_t	i_links_count;	/* Links count */
	uint32_t	i_blocks;	/* Blocks count */
	uint32_t	i_flags;	/* File flags */
	uint32_t	dummy;
	uint32_t	i_block[15];    /* Pointers to blocks (or extent tree root) */
	uint32_t	i_generation;   /* 0x64 */
	uint32_t	i_file_acl;     /* 0x68 */
	uint32_t	i_size_high;    /* 0x6C: dirs=dir_acl; regular files=high 32 bits of size (LARGE_FILE) */
	uint32_t	i_faddr;        /* 0x70 */
	uint32_t	i_osd2;         /* 0x74 */
	uint32_t	i_date;         /* 0x78 */
	uint32_t	i_time;         /* 0x7C (also l_i_checksum_lo) */
} EXT3_INODE;

_Static_assert(sizeof(EXT3_INODE) == 128, "ext3 inode layout");

/* 64-bit file size (LARGE_FILE): for regular files the high 32 bits live in
 * i_size_high (the ext2 dir_acl slot) under EXT2_FEATURE_RO_COMPAT_LARGE_FILE;
 * for a directory that slot is dir_acl, so only the low 32 bits are the size.
 * NB: named *_file_size to avoid colliding with ext3_inode_size(ext3_t*),
 * which returns the on-disk inode struct size. */
static inline uint64_t ext3_inode_file_size(const EXT3_INODE* n) {
	if((n->i_mode & EXT3_S_IFMT) == EXT3_S_IFREG)
		return (uint64_t)n->i_size | ((uint64_t)n->i_size_high << 32);
	return n->i_size;
}

static inline void ext3_inode_set_file_size(EXT3_INODE* n, uint64_t sz) {
	n->i_size = (uint32_t)(sz & 0xFFFFFFFFu);
	if((n->i_mode & EXT3_S_IFMT) == EXT3_S_IFREG)
		n->i_size_high = (uint32_t)(sz >> 32);
}

typedef struct ext3_dir_entry_2 {
	uint32_t	inode;			/* Inode number */
	uint16_t	rec_len;		/* Directory entry length */
	uint8_t		name_len;		/* Name length */
	uint8_t		file_type;
	char		name[255];      	/* File name */
} EXT3_DIR_T;

#define EXT3_MIN_BLOCK_SIZE 1024
#define EXT3_MAX_BLOCK_SIZE 4096
#define EXT3_DEFAULT_BLOCK_SIZE EXT3_MIN_BLOCK_SIZE

typedef int32_t (*read_block_func_t)(int32_t block, void* buf);
typedef int32_t (*read_blocks_func_t)(int32_t block, void* buf, uint32_t count);
typedef int32_t (*read_blocks_phys_func_t)(int32_t block, void* buf, uint32_t count, uint64_t buf_phys);

/* One contiguous extent of a read, in fs blocks, plus the physical address
 * of the caller-buffer slice it fills. */
typedef struct {
	uint32_t block;
	uint32_t blocks;
	uint64_t buf_phys;
} ext3_sg_run_t;
typedef int32_t (*read_runs_phys_func_t)(const ext3_sg_run_t* runs, uint32_t n);
/* Read n scattered fs blocks into one contiguous virtual buffer (metadata
 * prefetch: leaf indirect blocks are usually not physically contiguous). */
typedef int32_t (*read_scatter_func_t)(const uint32_t* blocks, uint32_t n, void* buf);

typedef int32_t (*write_block_func_t)(int32_t block, const void* buf);
typedef int32_t (*write_blocks_func_t)(int32_t block, const void* buf, uint32_t count);
typedef int32_t (*write_blocks_phys_func_t)(int32_t block, const void* buf, uint32_t count, uint64_t buf_phys);
typedef int32_t (*flush_func_t)(void);

/* forward declaration, see ext3/jbd.h (plain struct tag: jbd.h's typedef
 * must stay the only definition of jbd_t) */
struct jbd;

/* dirty metadata block cache (journaled writes pending commit) */
typedef struct ext3_blkcache {
	uint32_t blk;
	struct ext3_blkcache* next;
	char data[EXT3_MAX_BLOCK_SIZE];
} ext3_blkcache_t;

#define EXT3_CACHE_BUCKETS 128

typedef struct {
	int32_t group_num;
	EXT3_SUPER super;
	EXT3_GD* gds;
	uint32_t next_alloc_block;

	/* ext2/ext3/ext4 geometry decoded at mount */
	uint32_t desc_size;		/* 32 or 64 */
	uint32_t csum_seed;		/* crc32c seed for metadata_csum */
	uint8_t has_64bit;
	uint8_t has_metadata_csum;
	uint8_t has_extents;		/* EXTENTS feature: new inodes use extents */
	uint8_t has_flex_bg;

	/* deferred metadata write-back (batched like the ext2 library until
	 * put_node/commit merge the bitmap/GDT/super writes) */
	uint8_t* dirty_gds;
	uint8_t dirty_super;

	/* raw fs-block IO (e.g. sd_read/sd_write), block size is the fs one */
	read_block_func_t read_block;
	read_blocks_func_t read_blocks;
	read_blocks_phys_func_t read_blocks_phys;
	/* optional: read several extents in one go, keeping the device busy
	 * across their boundaries instead of draining per extent */
	read_runs_phys_func_t read_runs_phys;
	read_scatter_func_t read_scatter;
	write_block_func_t write_block;
	write_blocks_func_t write_blocks;
	write_blocks_phys_func_t write_blocks_phys;
	/* optional device barrier, called between journal IO phases */
	flush_func_t flush;

	/* journal state; NULL => ext2 compatible mode (no journal on fs) */
	struct jbd* journal;
	uint32_t journal_ino;
	EXT3_INODE journal_inode;
	uint32_t journal_txn_limit;	/* auto-commit threshold, in blocks */
	uint32_t recovered_txns;	/* stats filled by recovery at mount */
	uint32_t recovered_blocks;
	int32_t journal_error;		/* detailed JBD setup/recovery error */
	uint8_t error;			/* sticky: any commit/IO failure */
	uint8_t commit_pending;		/* committed txn awaits checkpoint (re)try */
	uint8_t readonly;			/* mounted without journal replay/write-back */

	/* dirty metadata block cache, hashed by blk */
	ext3_blkcache_t* cache[EXT3_CACHE_BUCKETS];
	uint32_t cache_size;
} ext3_t;

static inline uint32_t ext3_block_size(const ext3_t* ext3) {
	return EXT3_MIN_BLOCK_SIZE << ext3->super.s_log_block_size;
}

static inline uint32_t ext3_inode_size(const ext3_t* ext3) {
	return (ext3->super.s_inode_size == 0) ? 128U : (uint32_t)ext3->super.s_inode_size;
}

static inline uint32_t ext3_indirect_entries(const ext3_t* ext3) {
	return ext3_block_size(ext3) / sizeof(uint32_t);
}

static inline uint32_t ext3_group_start_block(const ext3_t* ext3, uint32_t group_index) {
	return ext3->super.s_first_data_block + (group_index * ext3->super.s_blocks_per_group);
}

static inline uint32_t ext3_gdt_start_block(const ext3_t* ext3) {
	return ext3->super.s_first_data_block + 1;
}

static inline uint32_t ext3_has_journal(const ext3_t* ext3) {
	return ext3->journal != NULL;
}

static inline int ext3_inode_is_extent(const EXT3_INODE* node) {
	return (node->i_flags & EXT4_EXTENTS_FL) != 0;
}

static inline uint64_t ext3_blocks_count(const ext3_t* ext3) {
	return (uint64_t)ext3->super.s_blocks_count |
		((uint64_t)ext3->super.s_blocks_count_hi << 32);
}

static inline uint64_t ext3_gd_block_bitmap(const ext3_t* ext3, const EXT3_GD* gd) {
	return (uint64_t)gd->bg_block_bitmap |
		(ext3->has_64bit ? ((uint64_t)gd->bg_block_bitmap_hi << 32) : 0);
}

static inline uint64_t ext3_gd_inode_bitmap(const ext3_t* ext3, const EXT3_GD* gd) {
	return (uint64_t)gd->bg_inode_bitmap |
		(ext3->has_64bit ? ((uint64_t)gd->bg_inode_bitmap_hi << 32) : 0);
}

static inline uint64_t ext3_gd_inode_table(const ext3_t* ext3, const EXT3_GD* gd) {
	return (uint64_t)gd->bg_inode_table |
		(ext3->has_64bit ? ((uint64_t)gd->bg_inode_table_hi << 32) : 0);
}

static inline uint32_t ext3_gd_free_blocks(const ext3_t* ext3, const EXT3_GD* gd) {
	return (uint32_t)gd->bg_free_blocks_count |
		(ext3->has_64bit ? ((uint32_t)gd->bg_free_blocks_count_hi << 16) : 0);
}

static inline void ext3_gd_set_free_blocks(const ext3_t* ext3, EXT3_GD* gd, uint32_t n) {
	gd->bg_free_blocks_count = (uint16_t)(n & 0xFFFFu);
	if(ext3->has_64bit)
		gd->bg_free_blocks_count_hi = (uint16_t)(n >> 16);
}

static inline uint32_t ext3_gd_free_inodes(const ext3_t* ext3, const EXT3_GD* gd) {
	return (uint32_t)gd->bg_free_inodes_count |
		(ext3->has_64bit ? ((uint32_t)gd->bg_free_inodes_count_hi << 16) : 0);
}

static inline void ext3_gd_set_free_inodes(const ext3_t* ext3, EXT3_GD* gd, uint32_t n) {
	gd->bg_free_inodes_count = (uint16_t)(n & 0xFFFFu);
	if(ext3->has_64bit)
		gd->bg_free_inodes_count_hi = (uint16_t)(n >> 16);
}

static inline uint32_t ext3_gd_used_dirs(const ext3_t* ext3, const EXT3_GD* gd) {
	return (uint32_t)gd->bg_used_dirs_count |
		(ext3->has_64bit ? ((uint32_t)gd->bg_used_dirs_count_hi << 16) : 0);
}

static inline void ext3_gd_set_used_dirs(const ext3_t* ext3, EXT3_GD* gd, uint32_t n) {
	gd->bg_used_dirs_count = (uint16_t)(n & 0xFFFFu);
	if(ext3->has_64bit)
		gd->bg_used_dirs_count_hi = (uint16_t)(n >> 16);
}

static inline uint32_t ext3_extent_actual_len(uint16_t ee_len) {
	return (ee_len > EXT4_EXT_UNINIT_FLAG) ?
		(uint32_t)(ee_len - EXT4_EXT_UNINIT_FLAG) : (uint32_t)ee_len;
}

static inline int ext3_extent_uninit(const EXT4_EXTENT* e) {
	return e->ee_len > EXT4_EXT_UNINIT_FLAG;
}

#endif
