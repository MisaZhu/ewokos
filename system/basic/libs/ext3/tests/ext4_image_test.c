#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#ifndef EXT3_SOURCE
#define EXT3_SOURCE "../src/ext3fs.c"
#endif
#include EXT3_SOURCE

static int imgfd = -1;
static uint32_t dev_bs = 1024;
static int writes_count = 0;
static int fail_io = 0;

void slog(const char* fmt, ...) { (void)fmt; }
int32_t sd_set_block_size(uint32_t n) { if(n != 1024 && n != 2048 && n != 4096) return -1; dev_bs = n; return 0; }
int32_t sd_set_max_sector_index(uint32_t n) { (void)n; return 0; }
void sd_set_buffer_size(uint32_t n) { (void)n; }
str_t* str_new(const char* s) {
    str_t* p = (str_t*)calloc(1, sizeof(str_t));
    size_t l = strlen(s);
    p->cstr = (char*)malloc(l + 1);
    memcpy(p->cstr, s, l + 1);
    p->len = (uint32_t)l; p->max = (uint32_t)l + 1;
    return p;
}
void str_free(str_t* s) { if(s) { free(s->cstr); free(s); } }
const char* vfs_dir_name(const char* fname, char* ret, uint32_t len) {
    const char* slash = strrchr(fname, '/');
    if(slash == NULL || slash == fname) { strncpy(ret, "/", len); ret[len-1]=0; }
    else { size_t n = (size_t)(slash - fname); if(n >= len) n = len - 1; memcpy(ret, fname, n); ret[n] = 0; }
    return ret;
}
const char* vfs_file_name(const char* fname, char* ret, uint32_t len) {
    const char* slash = strrchr(fname, '/');
    const char* name = slash ? slash + 1 : fname;
    strncpy(ret, name, len); ret[len-1] = 0;
    return ret;
}
static off_t block_off(int32_t block) { return (off_t)block * (off_t)dev_bs; }
static int32_t h_read_block(int32_t block, void* buf) {
    if(fail_io) return -1;
    ssize_t r = pread(imgfd, buf, dev_bs, block_off(block));
    return r == (ssize_t)dev_bs ? 0 : -1;
}
static int32_t h_write_block(int32_t block, const void* buf) {
    if(fail_io) return -1;
    writes_count++;
    ssize_t r = pwrite(imgfd, buf, dev_bs, block_off(block));
    return r == (ssize_t)dev_bs ? 0 : -1;
}
static int32_t h_read_blocks(int32_t block, void* buf, uint32_t count) {
    if(fail_io) return -1;
    size_t n = (size_t)count * dev_bs;
    ssize_t r = pread(imgfd, buf, n, block_off(block));
    return r == (ssize_t)n ? 0 : -1;
}
static int32_t h_write_blocks(int32_t block, const void* buf, uint32_t count) {
    if(fail_io) return -1;
    writes_count++;
    size_t n = (size_t)count * dev_bs;
    ssize_t r = pwrite(imgfd, buf, n, block_off(block));
    return r == (ssize_t)n ? 0 : -1;
}
static int32_t h_flush(void) { return fsync(imgfd); }

static ext3_t fs;
static EXT3_INODE rootnode;

static void assert_ok(int cond, const char* msg) {
    if(!cond) { fprintf(stderr, "FAIL: %s\n", msg); exit(1); }
}

static uint32_t create_file_in(uint32_t dirino, EXT3_INODE* dirnode, const char* name) {
    int32_t ino = ext3_create_file(&fs, dirino, dirnode, name, 0, 0, 0644);
    assert_ok(ino > 0, "create_file");
    return (uint32_t)ino;
}

static void write_file(uint32_t ino, const char* data, size_t len, off_t off) {
    EXT3_INODE node;
    assert_ok(ext3_node_by_ino(&fs, ino, &node) == 0, "node_by_ino write");
    int32_t wr = ext3_write_ino(&fs, ino, &node, data, (int32_t)len, off);
    assert_ok(wr == (int32_t)len, "write length");
    assert_ok(ext3_put_node(&fs, ino, &node) == 0, "put_node write");
    assert_ok(ext3_commit(&fs) == 0, "commit write");
}

static void check_read(uint32_t ino, const char* expect, size_t len, off_t off) {
    EXT3_INODE node;
    assert_ok(ext3_node_by_ino(&fs, ino, &node) == 0, "node_by_ino read");
    char* buf = (char*)malloc(len ? len : 1);
    memset(buf, 0xAA, len);
    int32_t rd = ext3_read(&fs, &node, buf, (int32_t)len, off);
    if(rd != (int32_t)len) fprintf(stderr, "check_read ino=%u off=%lld len=%zu rd=%d size=%llu flags=0x%x i_blocks=%u\n",
        ino, (long long)off, len, rd, (unsigned long long)ext3_inode_file_size(&node), node.i_flags, node.i_blocks);
    assert_ok(rd == (int32_t)len, "read length");
    if(memcmp(buf, expect, len) != 0) {
        fprintf(stderr, "FAIL: read data mismatch at off %lld len %zu\n", (long long)off, len);
        for(size_t i = 0; i < len; i++) if(buf[i] != expect[i]) {
            fprintf(stderr, "first diff at %zu: got %02x want %02x\n", i, (unsigned char)buf[i], (unsigned char)expect[i]);
            break;
        }
        exit(1);
    }
    free(buf);
}

int main(int argc, char** argv) {
    assert_ok(argc >= 2, "usage: ext4_image_test image");
    imgfd = open(argv[1], O_RDWR);
    assert_ok(imgfd >= 0, "open image");
    int32_t probed = ext3_probe(h_read_block);
    fprintf(stderr, "probe ret=%d\n", probed);
    assert_ok(probed == EXT3_PROBE_EXT4 || probed == EXT3_PROBE_EXT3, "probe fs");
    int is_ext4 = (probed == EXT3_PROBE_EXT4);
    int32_t ret = ext3_init_ex2(&fs, h_read_block, h_read_blocks, h_write_block, h_write_blocks, h_flush, 1 << 20);
    if(ret != 0) {
        fprintf(stderr, "FAIL: ext3_init_ex2 ret=%d jerr=%d\n", ret, fs.journal_error);
        return 1;
    }
    fprintf(stderr, "mounted ext4: md_csum=%u 64bit=%u extents=%u desc=%u inode_size=%u\n",
            fs.has_metadata_csum, fs.has_64bit, fs.has_extents, fs.desc_size, ext3_inode_size(&fs));
    if(is_ext4) assert_ok(fs.has_extents, "ext4 extents");
    assert_ok(ext3_node_by_ino(&fs, 2, &rootnode) == 0, "root inode");
    assert_ok(ext3_inode_is_extent(&rootnode) == is_ext4, "root extent flag matches");

    /* simple file */
    uint32_t f1 = create_file_in(2, &rootnode, "hello.txt");
    const char* msg = "hello ext4 world\n";
    write_file(f1, msg, strlen(msg), 0);
    check_read(f1, msg, strlen(msg), 0);

    /* overwrite inside existing block */
    write_file(f1, "HELLO", 5, 0);
    check_read(f1, "HELLO", 5, 0);
    check_read(f1, msg + 5, strlen(msg) - 5, 5);

    /* directory + nested file, 2MB sequential write/read */
    int32_t dirino32 = ext3_create_dir(&fs, 2, &rootnode, "d1", 0, 0, 0755);
    assert_ok(dirino32 > 0, "create_dir");
    uint32_t dirino = (uint32_t)dirino32;
    EXT3_INODE dirnode;
    assert_ok(ext3_node_by_ino(&fs, dirino, &dirnode) == 0, "dir inode");
    assert_ok(ext3_inode_is_extent(&dirnode) == is_ext4, "dir extent flag matches");

    uint32_t f2 = create_file_in(dirino, &dirnode, "big.bin");
    size_t biglen = 2 * 1024 * 1024 + 123;
    char* big = (char*)malloc(biglen);
    char* big2 = (char*)malloc(biglen + 64);
    for(size_t i = 0; i < biglen; i++) big[i] = (char)((i * 7 + (i >> 12)) & 0xFF);
    write_file(f2, big, biglen, 0);
    check_read(f2, big, biglen, 0);
    {
        EXT3_INODE n; assert_ok(ext3_node_by_ino(&fs, f2, &n) == 0, "big inode");
        assert_ok(ext3_inode_file_size(&n) == biglen, "big size");
        assert_ok(ext3_inode_is_extent(&n) == is_ext4, "big extent flag matches");
    }
    /* partial overwrite + append */
    memset(big2, 0, biglen);
    memcpy(big2, big, biglen);
    const char* tail = "appended tail";
    size_t taillen = strlen(tail);
    write_file(f2, "MID", 3, 4096 * 3 + 5);
    memcpy(big2 + 4096 * 3 + 5, "MID", 3);
    write_file(f2, tail, taillen, biglen);
    memcpy(big2 + biglen, tail, taillen);
    check_read(f2, big2, biglen + taillen, 0);
    free(big); free(big2);

    /* multiple extents: sparse odd blocks, forces inline root -> leaf block */
    uint32_t f3 = create_file_in(dirino, &dirnode, "sparse.bin");
    char blkdata[4096];
    for(int k = 0; k < 6; k++) {
        memset(blkdata, (char)('A' + k), sizeof(blkdata));
        write_file(f3, blkdata, sizeof(blkdata), (off_t)(k * 2) * 4096);
    }
    for(int k = 0; k < 6; k++) {
        memset(blkdata, (char)('A' + k), sizeof(blkdata));
        check_read(f3, blkdata, sizeof(blkdata), (off_t)(k * 2) * 4096);
        if(k < 5) {
            char zeros[4096]; memset(zeros, 0, sizeof(zeros));
            check_read(f3, zeros, sizeof(zeros), (off_t)(k * 2 + 1) * 4096);
        }
    }
    {
        EXT3_INODE n; assert_ok(ext3_node_by_ino(&fs, f3, &n) == 0, "sparse inode");
        const EXT4_EXT_HEADER* h = (const EXT4_EXT_HEADER*)n.i_block;
        if(is_ext4) {
            fprintf(stderr, "sparse extent tree: depth=%u entries=%u max=%u\n",
                    h->eh_depth, h->eh_entries, h->eh_max);
            assert_ok(h->eh_depth >= 1, "sparse grew extent tree");
        }
    }

    /* many small extents: grow past one 340-entry leaf block, forcing an
     * extent leaf split and a second root index */
    if(is_ext4) {
        EXT3_INODE rn; assert_ok(ext3_node_by_ino(&fs, 2, &rn) == 0, "root inode bigext");
        uint32_t f5 = create_file_in(2, &rn, "manyext.bin");
        char eb[4096];
        const int NEXT = 1400;
        for(int i = 0; i < NEXT; i++) {
            memset(eb, (char)('a' + (i % 26)), sizeof(eb));
            EXT3_INODE n;
            assert_ok(ext3_node_by_ino(&fs, f5, &n) == 0, "manyext inode");
            int32_t wr = ext3_write_ino(&fs, f5, &n, eb, 4096, (off_t)i * 2 * 4096);
            assert_ok(wr == 4096, "manyext write");
            assert_ok(ext3_put_node(&fs, f5, &n) == 0, "manyext put");
        }
        assert_ok(ext3_commit(&fs) == 0, "commit manyext");
        EXT3_INODE n; assert_ok(ext3_node_by_ino(&fs, f5, &n) == 0, "manyext final inode");
        const EXT4_EXT_HEADER* h = (const EXT4_EXT_HEADER*)n.i_block;
        fprintf(stderr, "manyext tree: depth=%u entries=%u\n", h->eh_depth, h->eh_entries);
        assert_ok(h->eh_depth >= 1, "manyext tree depth");
        if(h->eh_depth >= 1) assert_ok(h->eh_entries >= 1, "manyext entries");
        int checks[] = {0, 1, 200, 340, 399, 700, 1000, 1360, 1399};
        for(unsigned ci = 0; ci < sizeof(checks)/sizeof(checks[0]); ci++) {
            int i = checks[ci];
            memset(eb, (char)('a' + (i % 26)), sizeof(eb));
            check_read(f5, eb, sizeof(eb), (off_t)i * 2 * 4096);
            if(i != NEXT - 1) {
                char zeros[4096]; memset(zeros, 0, sizeof(zeros));
                check_read(f5, zeros, sizeof(zeros), (off_t)(i * 2 + 1) * 4096);
            }
        }
        assert_ok(ext3_unlink(&fs, "/manyext.bin") == 0, "unlink manyext");
        assert_ok(ext3_commit(&fs) == 0, "commit unlink manyext");
    }

    /* sub-block tail write */
    uint32_t f4 = create_file_in(dirino, &dirnode, "tail.bin");
    write_file(f4, "0123456789", 10, 4096 + 7);
    {
        char expect[10 + 7]; memset(expect, 0, sizeof(expect));
        char part[10]; memcpy(part, "0123456789", 10);
        char buf[17];
        memset(buf, 0, sizeof(buf)); memcpy(buf + 7, part, 10);
        EXT3_INODE n; ext3_node_by_ino(&fs, f4, &n);
        char out[17]; memset(out, 0x55, sizeof(out));
        int32_t rd = ext3_read(&fs, &n, out, 17, 4096);
        if(!(rd == 17 && memcmp(out, buf, 16) == 0)) {
            fprintf(stderr, "tail rd=%d size=%llu out=", rd, (unsigned long long)ext3_inode_file_size(&n));
            for(int i=0;i<17;i++) fprintf(stderr, "%02x", (unsigned char)out[i]);
            fprintf(stderr, " want=");
            for(int i=0;i<17;i++) fprintf(stderr, "%02x", (unsigned char)buf[i]);
            fprintf(stderr, "\n");
        }
        assert_ok(rd == 17 && memcmp(out, buf, 16) == 0, "sub-block tail");
        (void)expect;
    }

    /* truncate f1 */
    {
        EXT3_INODE n; assert_ok(ext3_node_by_ino(&fs, f1, &n) == 0, "f1 inode");
        assert_ok(ext3_truncate(&fs, f1, &n) == 0, "truncate");
        assert_ok(ext3_commit(&fs) == 0, "commit truncate");
        assert_ok(ext3_node_by_ino(&fs, f1, &n) == 0, "f1 inode after");
        assert_ok(ext3_inode_file_size(&n) == 0, "f1 size zero");
        assert_ok(ext3_inode_is_extent(&n) == is_ext4, "f1 extent flag preserved");
    }

    /* unlink nested + rmdir */
    assert_ok(ext3_unlink(&fs, "/d1/sparse.bin") == 0, "unlink sparse");
    assert_ok(ext3_unlink(&fs, "/d1/tail.bin") == 0, "unlink tail");
    assert_ok(ext3_unlink(&fs, "/d1/big.bin") == 0, "unlink big");
    assert_ok(ext3_commit(&fs) == 0, "commit unlink");
    assert_ok(ext3_rmdir(&fs, "/d1") == 0, "rmdir d1");
    assert_ok(ext3_commit(&fs) == 0, "commit rmdir");

    /* root dir growth: many files force second dir block + tail checksums */
    for(int i = 0; i < 120; i++) {
        char name[32];
        snprintf(name, sizeof(name), "manyfile_%03d.dat", i);
        EXT3_INODE rn; assert_ok(ext3_node_by_ino(&fs, 2, &rn) == 0, "root inode loop");
        uint32_t fi = create_file_in(2, &rn, name);
        char payload[64];
        snprintf(payload, sizeof(payload), "payload %d", i);
        write_file(fi, payload, strlen(payload), 0);
    }
    /* delete some to exercise dir entry removal */
    for(int i = 0; i < 120; i += 3) {
        char path[64];
        snprintf(path, sizeof(path), "/manyfile_%03d.dat", i);
        assert_ok(ext3_unlink(&fs, path) == 0, "unlink many");
    }
    assert_ok(ext3_commit(&fs) == 0, "commit many");
    /* verify one surviving file */
    {
        uint32_t ino = ext3_ino_by_fname(&fs, "/manyfile_001.dat", NULL);
        assert_ok(ino > 0, "lookup many");
        char payload[64]; snprintf(payload, sizeof(payload), "payload %d", 1);
        check_read(ino, payload, strlen(payload), 0);
    }

    ext3_quit(&fs);
    close(imgfd);
    fprintf(stderr, "ext4 host test PASS (writes=%d)\n", writes_count);
    return 0;
}
