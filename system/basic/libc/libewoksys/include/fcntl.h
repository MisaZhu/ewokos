#ifndef EWOKOS_LIBC_FCNTL_H
#define EWOKOS_LIBC_FCNTL_H

#include <stdarg.h>
#include <sys/types.h>

#define O_RDONLY 0x0000
#define O_WRONLY 0x0001
#define O_RDWR   0x0002
#define O_ACCMODE 0x0003
#define O_NONBLOCK 0x0004
#define O_EXCL   0x0008
#define O_CREAT  0x0040
#define O_TRUNC  0x0200
#define O_APPEND 0x0400
#define O_NOCTTY 0x0800
#define O_SYNC   0x1000
#define O_DSYNC  O_SYNC
#define O_RSYNC  O_SYNC
#define O_DIRECTORY 0x2000
#define O_NOFOLLOW  0x4000
#define O_CLOEXEC   0x8000

/*
 * O_LARGEFILE selects 64-bit off_t on platforms where off_t is 32 bits.
 * EwokOS has a single off_t and no open64/lseek64 family at all, so the
 * flag has nothing to select - which is exactly why it is 0.
 *
 * 0 is safe in a way a made-up bit value would not be: open() ORs its flags
 * together and passes them to the VFS, so any nonzero value we invented
 * would land in the VFS's flag word and could be mistaken for a real mode
 * bit.  A zero flag is a no-op, which is precisely the semantics wanted.
 *
 * Required by qfsfileengine_unix.cpp, which ORs it into the flags it builds
 * for QFile::open on the !QT_NO_LARGEFILE path.
 */
#define O_LARGEFILE 0

#define FD_CLOEXEC 0x0001

/* *at() family constants (POSIX values).  The VFS has no symlinks, so
 * AT_SYMLINK_NOFOLLOW behaves like plain stat(); AT_EMPTY_PATH stats the
 * dirfd itself. */
#define AT_FDCWD            (-100)
#define AT_SYMLINK_NOFOLLOW 0x100
#define AT_REMOVEDIR        0x200
#define AT_SYMLINK_FOLLOW   0x400
#define AT_EMPTY_PATH       0x1000

#define F_GETFD  1
#define F_SETFD  2
#define F_GETFL  3
#define F_SETFL  4
#define F_DUPFD  5
#define F_DUPFD_CLOEXEC 6

/*
 * POSIX record locking.  The VFS has no lock manager, so fcntl() rejects
 * these commands with ENOSYS; the constants and struct flock exist so
 * ported code (CPython's fcntl.flock/lockf fallbacks) compiles unchanged.
 * Values continue the local F_* numbering (not the Linux one).
 */
#define F_GETLK  7
#define F_SETLK  8
#define F_SETLKW 9

#define F_RDLCK 0
#define F_WRLCK 1
#define F_UNLCK 2

struct flock {
    short l_type;
    short l_whence;
    off_t l_start;
    off_t l_len;
    pid_t l_pid;
};

/* pipe2()/dup3() flags */
#define O_NDELAY O_NONBLOCK

#ifdef __cplusplus
extern "C" {
#endif

int open(const char *pathname, int flags, ...);
int creat(const char *pathname, mode_t mode);
int fcntl(int fd, int cmd, ...);
int chmod(const char *pathname, mode_t mode);
int fchmod(int fd, mode_t mode);

#ifdef __cplusplus
}
#endif

#endif
