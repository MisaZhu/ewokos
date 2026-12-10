/* Device callbacks may yield to another sdfsd reader while filling metadata.
 * Nest a second public read at that exact point to reproduce the cache race
 * deterministically, without relying on host thread scheduling. */
#include <assert.h>
#include <stdio.h>
#ifndef EXT3_SOURCE
#define EXT3_SOURCE "../src/ext3fs.c"
#endif
#include EXT3_SOURCE

static ext3_t fs;
static EXT3_INODE other;
static int nest_read, indirect_reads, writes;

void slog(const char *format, ...) { (void)format; }
str_t* str_new(const char *s) { (void)s; abort(); }
void str_free(str_t *s) { (void)s; abort(); }
int32_t sd_set_block_size(uint32_t n) { (void)n; return 0; }
int32_t sd_set_max_sector_index(uint32_t n) { (void)n; return 0; }
void sd_set_buffer_size(uint32_t n) { (void)n; }
const char* vfs_dir_name(const char* s, char* d, uint32_t n) {
    (void)s; (void)d; (void)n; abort();
}
const char* vfs_file_name(const char* s, char* d, uint32_t n) {
    (void)s; (void)d; (void)n; abort();
}

static int32_t read_disk(int32_t block, void *buf) {
    uint32_t bytes = ext3_block_size(&fs);
    memset(buf, 0, bytes);
    if (block == 10 || block == 11 || block == 30 || (block >= 20 && block <= 22)) {
        indirect_reads++;
        if(block == 30) ((uint32_t*)buf)[0] = 10;
        else if(block == 10 || block == 11) {
            ((uint32_t*)buf)[0] = block == 10 ? 20 : 22;
            ((uint32_t*)buf)[1] = 21;
        }
        else for(unsigned i = 0; i < bytes / 4; i++)
            ((uint32_t*)buf)[i] = (block == 22 ? 20000 : 10000) + (block == 21 ? bytes / 4 : 0) + i;
        if(block == 20 && nest_read) {
            char nested[EXT3_MAX_BLOCK_SIZE];
            nest_read = 0;
            assert(ext3_read(&fs, &other, nested, bytes, (12 + bytes / 4) * bytes) == (int)bytes);
            for(unsigned i = 0; i < bytes; i++) assert(nested[i] == 'B');
        }
    } else if(block >= 10000 && block < 20000) {
        memset(buf, 'A', bytes);
    } else if(block >= 20000 && block < 30000) {
        memset(buf, 'B', bytes);
    } else if (block == 1 || block == 2) {
        indirect_reads++;
        for (unsigned i = 0; i < bytes / 4; i++)
            ((uint32_t *)buf)[i] = (block == 1 ? 100 : 200) + i;
        if (block == 1 && nest_read) {
            char nested[EXT3_MAX_BLOCK_SIZE];
            nest_read = 0;
            assert(ext3_read(&fs, &other, nested, bytes, 12 * bytes) == (int)bytes);
            for (unsigned i = 0; i < bytes; i++) assert(nested[i] == 'B');
        }
    } else if (block >= 100 && block < 200) {
        memset(buf, 'A', bytes);
    } else if (block >= 200 && block < 300) {
        memset(buf, 'B', bytes);
    } else if (block == 300) {
        memset(buf, 'C', bytes);
    } else {
        assert(!"unexpected disk block");
    }
    return 0;
}

static int32_t write_disk(int32_t block, const void *buf) {
    (void)block; (void)buf; writes++; return 0;
}

static void check_bytes(const char *buf, unsigned n, char expected) {
    for (unsigned i = 0; i < n; i++) assert(buf[i] == expected);
}

static char *sg_dst;
static unsigned sg_runs, sg_calls;

/* Stand-in for the device: fill each extent at its own buffer offset. */
static int32_t sg_read_runs(const ext3_sg_run_t *runs, uint32_t n) {
    uint32_t bytes = ext3_block_size(&fs);
    sg_calls++;
    for (uint32_t i = 0; i < n; i++) {
        assert(runs[i].blocks > 0);
        uint64_t off = runs[i].buf_phys - 0x100000;
        for (uint32_t b = 0; b < runs[i].blocks; b++) {
            char tmp[EXT3_MAX_BLOCK_SIZE];
            assert(read_disk((int32_t)(runs[i].block + b), tmp) == 0);
            memcpy(sg_dst + off + (uint64_t)b * bytes, tmp, bytes);
        }
        sg_runs++;
    }
    return 0;
}

int main(void) {
    for (unsigned log = 0; log <= 2; log++) {
        memset(&fs, 0, sizeof(fs));
        fs.super.s_log_block_size = log;
        fs.read_block = read_disk;
        fs.write_block = write_disk;
        unsigned bytes = ext3_block_size(&fs);
        EXT3_INODE inode = {0};
        inode.i_block[12] = 1;
        inode.i_size = 16 * bytes;
        other = inode;
        other.i_block[12] = 2;
        char data[4 * EXT3_MAX_BLOCK_SIZE];

        /* Includes both the aligned fast path and a partial-block read. */
        for (int partial = 0; partial <= 1; partial++) {
            _cached_indirect_blk = _cached_indirect_dirty = 0;
            for (unsigned _i = 0; _i < EXT3_IND_CACHE; _i++) _ind_cache[_i].blk = 0;
            nest_read = 1;
            unsigned n = partial ? bytes - 17 : bytes;
            assert(ext3_read(&fs, &inode, data, n, 12 * bytes + partial) == (int)n);
            check_bytes(data, n, 'A');
            assert(!nest_read);
        }

        /* A sequential request should fetch its indirect block only once. */
        _cached_indirect_blk = _cached_indirect_dirty = 0;
        for (unsigned _i = 0; _i < EXT3_IND_CACHE; _i++) _ind_cache[_i].blk = 0;
        indirect_reads = 0;
        assert(ext3_read(&fs, &inode, data, 4 * bytes, 12 * bytes) == (int)(4 * bytes));
        check_bytes(data, 4 * bytes, 'A');
        assert(indirect_reads == 1);

        /* Readers must see deferred writes without evicting/flushing them. */
        _cached_indirect_blk = 1;
        _cached_indirect_dirty = 1;
        _cached_indirect_block[0] = 300;
        writes = 0;
        assert(ext3_read(&fs, &other, data, bytes, 12 * bytes) == (int)bytes);
        check_bytes(data, bytes, 'B');
        assert(_cached_indirect_blk == 1 && _cached_indirect_dirty == 1);
        assert(_cached_indirect_block[0] == 300 && writes == 0);
        assert(ext3_read(&fs, &inode, data, bytes, 12 * bytes) == (int)bytes);
        check_bytes(data, bytes, 'C');
        _cached_indirect_blk = _cached_indirect_dirty = 0;
        for (unsigned _i = 0; _i < EXT3_IND_CACHE; _i++) _ind_cache[_i].blk = 0;
        /* Doubly indirect sequential reads need two index reads, not two
         * per data block (including speculative contiguous-run lookahead). */
        unsigned entries = bytes / 4;
        inode.i_block[13] = 10;
        inode.i_size = (12 + entries + entries * 2) * bytes;
        other = inode;
        other.i_block[13] = 11;
        for (unsigned _i = 0; _i < EXT3_IND_CACHE; _i++) _ind_cache[_i].blk = 0;
        indirect_reads = 0;
        assert(ext3_read(&fs, &inode, data, 4 * bytes, (12 + entries) * bytes) == (int)(4 * bytes));
        check_bytes(data, 4 * bytes, 'A');
        assert(indirect_reads == 2);
        /* Crossing a leaf boundary reuses its parent and refreshes the leaf. */
        for (unsigned _i = 0; _i < EXT3_IND_CACHE; _i++) _ind_cache[_i].blk = 0;
        indirect_reads = 0;
        assert(ext3_read(&fs, &inode, data, 4 * bytes, (12 + entries * 2 - 2) * bytes) == (int)(4 * bytes));
        check_bytes(data, 4 * bytes, 'A');
        assert(indirect_reads == 3);
        for (unsigned _i = 0; _i < EXT3_IND_CACHE; _i++) _ind_cache[_i].blk = 0;
        nest_read = 1;
        assert(ext3_read(&fs, &inode, data, bytes, (12 + entries) * bytes) == (int)bytes);
        check_bytes(data, bytes, 'A');
        assert(!nest_read);
        /* Sparse subtrees and an index I/O failure must not expose stale data. */
        inode.i_block[13] = 0;
        assert(ext3_read(&fs, &inode, data, bytes, (12 + entries) * bytes) == (int)bytes);
        check_bytes(data, bytes, 0);
        inode.i_block[13] = 10;
        /* Triple indirect mapping, independent of the 32-bit inode size. */
        inode.i_block[14] = 30;
        ext3_read_map_t map = {0};
        int32_t mapped = 0;
        for (unsigned _i = 0; _i < EXT3_IND_CACHE; _i++) _ind_cache[_i].blk = 0;
        indirect_reads = 0;
        for(unsigned i = 0; i < 4; i++) {
            assert(ext3_map_data_block(&fs, &inode, 12 + entries + entries * entries + i, &mapped, &map) == 0);
            assert(mapped == (int32_t)(10000 + i));
        }
        assert(indirect_reads == 3);
        /* Scattered phys read: one extent per block, so the run list must be
         * collected, flushed and accounted without losing or reordering data. */
        {
            static char sgbuf[16 * EXT3_MAX_BLOCK_SIZE];
            for (unsigned _i = 0; _i < EXT3_IND_CACHE; _i++) _ind_cache[_i].blk = 0;
            _cached_indirect_blk = 1;
            _cached_indirect_dirty = 1;
            for (unsigned i = 0; i < entries; i++)
                _cached_indirect_block[i] = (i % 2) ? 20000 + i : 10000 + i;
            inode.i_block[12] = 1;
            inode.i_block[13] = 0;
            inode.i_block[14] = 0;
            inode.i_size = (12 + 16) * bytes;
            sg_dst = sgbuf;
            sg_runs = sg_calls = 0;
            fs.read_runs_phys = sg_read_runs;
            assert(ext3_read_phys(&fs, &inode, sgbuf, 0x100000,
                    16 * bytes, 12 * bytes) == (int)(16 * bytes));
            for (unsigned i = 0; i < 16 * bytes; i++)
                assert(sgbuf[i] == ((i / bytes) % 2 ? 'B' : 'A'));
            assert(sg_runs == 16 && sg_calls >= 1);
            /* A sub-block tail must flush the queued extents first. */
            sg_runs = sg_calls = 0;
            assert(ext3_read_phys(&fs, &inode, sgbuf, 0x100000,
                    2 * bytes + 17, 12 * bytes) == (int)(2 * bytes + 17));
            for (unsigned i = 0; i < 2 * bytes; i++)
                assert(sgbuf[i] == ((i / bytes) % 2 ? 'B' : 'A'));
            assert(sg_runs == 2);
            fs.read_runs_phys = NULL;
            _cached_indirect_blk = _cached_indirect_dirty = 0;
            for (unsigned _i = 0; _i < EXT3_IND_CACHE; _i++) _ind_cache[_i].blk = 0;
        }
        printf("ext3 read reentrancy: %u-byte blocks PASS\n", bytes);
    }
    return 0;
}
