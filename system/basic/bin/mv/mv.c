/*
 * mv - move (rename) files and directories, GNU/Linux command-line compatible.
 *
 * Supports the three coreutils forms:
 *   mv [OPTION]... [-T] SOURCE DEST
 *   mv [OPTION]... SOURCE... DIRECTORY
 *   mv [OPTION]... -t DIRECTORY SOURCE...
 *
 * Directories are moved whole without needing -r, exactly as in GNU mv.
 * Like GNU mv, directories are never merged: moving onto an existing
 * non-empty directory fails with "Directory not empty"; an existing EMPTY
 * destination directory is replaced.
 *
 * EwokOS-specific notes:
 *  - The VFS has no atomic rename. libc rename() is a copy+unlink hook that
 *    only handles regular files; for directories it fails with EINVAL, so a
 *    directory move falls back to a recursive copy (mode/ownership preserved)
 *    followed by a recursive removal of the source. The source tree is only
 *    removed after the copy fully succeeded.
 *  - There are no symbolic or hard links: lstat()==stat(), so -H/-L/-P style
 *    dereference questions do not arise.
 *  - utimes() is a no-op stub; timestamps are passed along but cannot be
 *    stored by the VFS. st_dev is always 0, so every move looks "same-device"
 *    to the type checks even though the data is physically copied.
 */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <fcntl.h>
#include <errno.h>
#include <dirent.h>
#include <getopt.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <ewoksys/vfs.h>

#define PROG "mv"
#define MV_BUF_SIZE (1024 * 256)

/* Long-only option codes, kept out of the ASCII range so they never collide
 * with a short-option character returned by getopt_long(). */
enum {
    OPT_BACKUP = 256,
    OPT_STRIP_SLASHES,
    OPT_HELP,
    OPT_VERSION
};

/* -f / -i / -n are mutually exclusive; the last one given wins, as in GNU mv. */
enum {
    OVERWRITE_DEFAULT = 0,   /* also -f: overwrite without prompting */
    OVERWRITE_PROMPT,        /* -i */
    OVERWRITE_NEVER          /* -n */
};

/* ── option state ── */
static int opt_verbose = 0;          /* -v */
static int opt_update = 0;           /* -u */
static int opt_no_target_dir = 0;    /* -T */
static int opt_backup = 0;           /* -b / --backup / -S */
static int overwrite_mode = OVERWRITE_DEFAULT;
static const char* opt_backup_suffix = "~";  /* -S */
static const char* opt_target_dir = NULL;    /* -t DIR */

/* runtime */
static int g_status = 0;   /* exit status; set to 1 once any move fails */
static char* g_buf = NULL; /* shared data-copy buffer */

static const struct option long_opts[] = {
    {"backup",                 optional_argument, 0, OPT_BACKUP},
    {"force",                  no_argument,       0, 'f'},
    {"help",                   no_argument,       0, OPT_HELP},
    {"interactive",            no_argument,       0, 'i'},
    {"no-clobber",             no_argument,       0, 'n'},
    {"no-target-directory",    no_argument,       0, 'T'},
    {"strip-trailing-slashes", no_argument,       0, OPT_STRIP_SLASHES},
    {"suffix",                 required_argument, 0, 'S'},
    {"target-directory",       required_argument, 0, 't'},
    {"update",                 no_argument,       0, 'u'},
    {"verbose",                no_argument,       0, 'v'},
    {"version",                no_argument,       0, OPT_VERSION},
    {0, 0, 0, 0}
};

/* ── small path helpers ── */

static void strip_trailing_slashes(char* path) {
    size_t len = strlen(path);
    while(len > 1 && path[len - 1] == '/')
        path[--len] = '\0';
}

/* Last path component, ignoring trailing slashes (basename(1) semantics). */
static const char* base_name(const char* path) {
    size_t len = strlen(path);
    const char* p;
    while(len > 1 && path[len - 1] == '/')
        len--;
    p = path + len;
    while(p > path && *(p - 1) != '/')
        p--;
    return p;
}

static int join_path(char* out, size_t outsz, const char* dir, const char* name) {
    int n;
    size_t dlen = strlen(dir);
    if(dlen > 0 && dir[dlen - 1] == '/')
        n = snprintf(out, outsz, "%s%s", dir, name);
    else
        n = snprintf(out, outsz, "%s/%s", dir, name);
    return (n < 0 || (size_t)n >= outsz) ? -1 : 0;
}

/* Resolve a command-line operand to an absolute path with trailing slashes
 * removed. vfs_fullname() is pure string work, so it is valid for a
 * destination that does not exist yet. */
static int resolve_abs(const char* arg, char* out, size_t outsz) {
    char tmp[FS_FULL_NAME_MAX + 1];
    memset(tmp, 0, sizeof(tmp));
    vfs_fullname(arg, tmp, FS_FULL_NAME_MAX);
    strip_trailing_slashes(tmp);
    if(tmp[0] == '\0' || strlen(tmp) >= outsz)
        return -1;
    strcpy(out, tmp);
    return 0;
}

static void report_move(const char* src, const char* dst) {
    if(opt_verbose)
        printf("renamed '%s' -> '%s'\n", src, dst);
}

static int prompt_yes(const char* dst) {
    char line[16];
    fprintf(stderr, "%s: overwrite '%s'? ", PROG, dst);
    fflush(stderr);
    if(fgets(line, sizeof(line), stdin) == NULL)
        return 0;
    return (line[0] == 'y' || line[0] == 'Y');
}

static int backup_name(const char* dst, char* out, size_t outsz) {
    int n = snprintf(out, outsz, "%s%s", dst, opt_backup_suffix);
    return (n < 0 || (size_t)n >= outsz) ? -1 : 0;
}

/* ── copy primitives (fallback for moves the VFS cannot rename) ── */

/* mv always carries the source attributes across; ownership and timestamps
 * are best-effort (utimes() is a VFS no-op on EwokOS). */
static void attrs_apply(const char* dst, const struct stat* sst) {
    chmod(dst, sst->st_mode & 07777);
    chown(dst, (int)sst->st_uid, (int)sst->st_gid);
}

static int copy_regular(const char* src, const char* dst, const struct stat* sst) {
    int fd_in, fd_out, rc = 0;

    fd_in = open(src, O_RDONLY);
    if(fd_in < 0) {
        fprintf(stderr, "%s: cannot open '%s' for reading: %s\n", PROG, src, strerror(errno));
        g_status = 1;
        return -1;
    }

    fd_out = open(dst, O_WRONLY | O_CREAT | O_TRUNC, sst->st_mode & 07777);
    if(fd_out < 0) {
        fprintf(stderr, "%s: cannot create regular file '%s': %s\n", PROG, dst, strerror(errno));
        close(fd_in);
        g_status = 1;
        return -1;
    }

    while(1) {
        ssize_t rd = read(fd_in, g_buf, MV_BUF_SIZE);
        ssize_t off = 0;
        if(rd == 0)
            break;
        if(rd < 0) {
            fprintf(stderr, "%s: error reading '%s': %s\n", PROG, src, strerror(errno));
            rc = -1;
            break;
        }
        while(off < rd) {
            ssize_t wr = write(fd_out, g_buf + off, (size_t)(rd - off));
            if(wr > 0) { off += wr; continue; }
            if(wr < 0 && (errno == EAGAIN || errno == EINTR)) { usleep(1000); continue; }
            fprintf(stderr, "%s: error writing '%s': %s\n", PROG, dst, strerror(errno));
            rc = -1;
            goto out;
        }
    }

out:
    close(fd_in);
    /* _open() filters the create mode through the umask; restore the exact
     * source mode so a moved file keeps its permissions. */
    if(rc == 0)
        fchmod(fd_out, sst->st_mode & 07777);
    close(fd_out);

    if(rc == 0) {
        chown(dst, (int)sst->st_uid, (int)sst->st_gid);
    } else {
        unlink(dst);  /* never leave a half-written destination behind */
        g_status = 1;
    }
    return rc;
}

static int copy_tree_entry(const char* src, const char* dst);

static int copy_directory(const char* src, const char* dst, const struct stat* sst) {
    DIR* dp;
    struct dirent* de;
    int rc = 0;

    /* u+wx so the tree can be populated even if the source is read-only;
     * the real mode is applied after the children are copied. */
    if(mkdir(dst, (sst->st_mode & 07777) | S_IRWXU) != 0) {
        fprintf(stderr, "%s: cannot create directory '%s': %s\n",
                PROG, dst, strerror(errno));
        g_status = 1;
        return -1;
    }

    dp = opendir(src);
    if(dp == NULL) {
        fprintf(stderr, "%s: cannot open directory '%s': %s\n", PROG, src, strerror(errno));
        rmdir(dst);
        g_status = 1;
        return -1;
    }
    while((de = readdir(dp)) != NULL) {
        char csrc[FS_FULL_NAME_MAX + 1];
        char cdst[FS_FULL_NAME_MAX + 1];
        const char* nm = de->d_name;
        if(nm[0] == '\0' || strcmp(nm, ".") == 0 || strcmp(nm, "..") == 0)
            continue;
        if(strchr(nm, '/') != NULL)
            continue;
        if(join_path(csrc, sizeof(csrc), src, nm) != 0 ||
           join_path(cdst, sizeof(cdst), dst, nm) != 0) {
            fprintf(stderr, "%s: path too long: '%s/%s'\n", PROG, src, nm);
            rc = -1;
            g_status = 1;
            continue;
        }
        if(copy_tree_entry(csrc, cdst) != 0)
            rc = -1;
    }
    closedir(dp);

    attrs_apply(dst, sst);
    return rc;
}

static int copy_tree_entry(const char* src, const char* dst) {
    struct stat st;

    if(lstat(src, &st) != 0) {
        fprintf(stderr, "%s: cannot stat '%s': %s\n", PROG, src, strerror(errno));
        g_status = 1;
        return -1;
    }
    if(S_ISDIR(st.st_mode))
        return copy_directory(src, dst, &st);
    if(S_ISREG(st.st_mode))
        return copy_regular(src, dst, &st);
    if(S_ISFIFO(st.st_mode)) {
        if(mkfifo(dst, st.st_mode & 07777) != 0) {
            fprintf(stderr, "%s: cannot create fifo '%s': %s\n", PROG, dst, strerror(errno));
            g_status = 1;
            return -1;
        }
        attrs_apply(dst, &st);
        return 0;
    }
    /* character / block / socket nodes: mknod() is unavailable on EwokOS. */
    fprintf(stderr, "%s: cannot copy special file '%s': Operation not supported\n",
            PROG, src);
    g_status = 1;
    return -1;
}

/* ── recursive source removal (only after a fully successful copy) ── */

static int remove_tree(const char* path) {
    struct stat st;
    DIR* dp;
    struct dirent* de;
    int rc = 0;

    if(lstat(path, &st) != 0) {
        fprintf(stderr, "%s: cannot stat '%s': %s\n", PROG, path, strerror(errno));
        g_status = 1;
        return -1;
    }
    if(!S_ISDIR(st.st_mode)) {
        if(unlink(path) != 0) {
            fprintf(stderr, "%s: cannot remove '%s': %s\n", PROG, path, strerror(errno));
            g_status = 1;
            return -1;
        }
        return 0;
    }

    dp = opendir(path);
    if(dp == NULL) {
        fprintf(stderr, "%s: cannot open directory '%s': %s\n", PROG, path, strerror(errno));
        g_status = 1;
        return -1;
    }
    while((de = readdir(dp)) != NULL) {
        char child[FS_FULL_NAME_MAX + 1];
        const char* nm = de->d_name;
        if(nm[0] == '\0' || strcmp(nm, ".") == 0 || strcmp(nm, "..") == 0)
            continue;
        if(strchr(nm, '/') != NULL)
            continue;
        if(join_path(child, sizeof(child), path, nm) != 0) {
            fprintf(stderr, "%s: path too long: '%s/%s'\n", PROG, path, nm);
            rc = -1;
            g_status = 1;
            continue;
        }
        if(remove_tree(child) != 0)
            rc = -1;
    }
    closedir(dp);

    if(rmdir(path) != 0) {
        fprintf(stderr, "%s: cannot remove directory '%s': %s\n", PROG, path, strerror(errno));
        g_status = 1;
        rc = -1;
    }
    return rc;
}

/* ── move core ── */

static int dir_is_empty(const char* path) {
    DIR* dp = opendir(path);
    struct dirent* de;
    int empty = 1;
    if(dp == NULL)
        return 0;
    while((de = readdir(dp)) != NULL) {
        const char* nm = de->d_name;
        if(nm[0] == '\0' || strcmp(nm, ".") == 0 || strcmp(nm, "..") == 0)
            continue;
        empty = 0;
        break;
    }
    closedir(dp);
    return empty;
}

static int move_entry(const char* src, const char* dst, int backup_pass);

/* Replace dst with src. Any existing dst has already passed the overwrite
 * policy checks (or this is a backup pass, which always replaces). */
static int move_replace(const char* src, const char* dst, const struct stat* sst) {
    if(S_ISREG(sst->st_mode)) {
        /* libc rename() is copy+unlink and keeps the source mode. */
        if(rename(src, dst) == 0) {
            report_move(src, dst);
            return 0;
        }
        /* Fall back to an explicit copy+unlink if the rename hook failed
         * (e.g. the destination vanished or a driver quirk broke it). */
        if(copy_regular(src, dst, sst) != 0)
            return -1;
        report_move(src, dst);
        if(unlink(src) != 0) {
            fprintf(stderr, "%s: cannot remove '%s': %s\n", PROG, src, strerror(errno));
            g_status = 1;
            return -1;
        }
        return 0;
    }

    if(S_ISDIR(sst->st_mode)) {
        report_move(src, dst);
        if(copy_tree_entry(src, dst) != 0)
            return -1;   /* keep the source intact on a partial copy */
        return remove_tree(src);
    }

    if(S_ISFIFO(sst->st_mode)) {
        if(mkfifo(dst, sst->st_mode & 07777) != 0) {
            fprintf(stderr, "%s: cannot create fifo '%s': %s\n", PROG, dst, strerror(errno));
            g_status = 1;
            return -1;
        }
        attrs_apply(dst, sst);
        report_move(src, dst);
        if(unlink(src) != 0) {
            fprintf(stderr, "%s: cannot remove '%s': %s\n", PROG, src, strerror(errno));
            g_status = 1;
            return -1;
        }
        return 0;
    }

    fprintf(stderr, "%s: cannot move special file '%s': Operation not supported\n",
            PROG, src);
    g_status = 1;
    return -1;
}

/* backup_pass: moving an existing destination aside for -b/--backup; the
 * overwrite policy (-n/-u/-i/-b) does not apply to the backup itself. */
static int move_entry(const char* src, const char* dst, int backup_pass) {
    struct stat sst, dst_st;
    int dst_exists;
    size_t slen;

    if(strcmp(src, dst) == 0) {
        fprintf(stderr, "%s: '%s' and '%s' are the same file\n", PROG, src, dst);
        g_status = 1;
        return -1;
    }

    if(lstat(src, &sst) != 0) {
        fprintf(stderr, "%s: cannot stat '%s': %s\n", PROG, src, strerror(errno));
        g_status = 1;
        return -1;
    }

    /* Refuse to move a directory into itself (dst nested under src). */
    slen = strlen(src);
    if(S_ISDIR(sst.st_mode) && strncmp(dst, src, slen) == 0 && dst[slen] == '/') {
        fprintf(stderr, "%s: cannot move '%s' to a subdirectory of itself, '%s'\n",
                PROG, src, dst);
        g_status = 1;
        return -1;
    }

    dst_exists = (stat(dst, &dst_st) == 0);
    if(dst_exists) {
        if(S_ISDIR(sst.st_mode) && !S_ISDIR(dst_st.st_mode)) {
            fprintf(stderr, "%s: cannot overwrite non-directory '%s' with directory '%s'\n",
                    PROG, dst, src);
            g_status = 1;
            return -1;
        }
        if(!S_ISDIR(sst.st_mode) && S_ISDIR(dst_st.st_mode)) {
            fprintf(stderr, "%s: cannot overwrite directory '%s' with non-directory '%s'\n",
                    PROG, dst, src);
            g_status = 1;
            return -1;
        }
        /* GNU mv never merges directories: an existing destination directory
         * can only be replaced when it is empty. */
        if(S_ISDIR(sst.st_mode) && S_ISDIR(dst_st.st_mode) && !dir_is_empty(dst)) {
            fprintf(stderr, "%s: cannot move '%s' to '%s': Directory not empty\n",
                    PROG, src, dst);
            g_status = 1;
            return -1;
        }

        if(!backup_pass) {
            if(overwrite_mode == OVERWRITE_NEVER)
                return 0;
            if(opt_update && dst_st.st_mtime >= sst.st_mtime)
                return 0;
            if(overwrite_mode == OVERWRITE_PROMPT && !prompt_yes(dst))
                return 0;

            if(opt_backup) {
                char bak[FS_FULL_NAME_MAX + 1];
                if(backup_name(dst, bak, sizeof(bak)) != 0) {
                    fprintf(stderr, "%s: backup name too long for '%s'\n", PROG, dst);
                    g_status = 1;
                    return -1;
                }
                if(move_entry(dst, bak, 1) != 0)
                    return -1;
            } else {
                int rmdir_ok = S_ISDIR(dst_st.st_mode) ?
                               (rmdir(dst) == 0) : (unlink(dst) == 0);
                if(!rmdir_ok) {
                    fprintf(stderr, "%s: cannot remove '%s': %s\n", PROG, dst, strerror(errno));
                    g_status = 1;
                    return -1;
                }
            }
        } else {
            /* Backup pass: silently replace whatever sits at the backup name. */
            if(S_ISDIR(dst_st.st_mode)) {
                if(remove_tree(dst) != 0)
                    return -1;
            } else if(unlink(dst) != 0) {
                fprintf(stderr, "%s: cannot remove '%s': %s\n", PROG, dst, strerror(errno));
                g_status = 1;
                return -1;
            }
        }
    }

    return move_replace(src, dst, &sst);
}

/* Move one source operand into an existing target directory. */
static void move_into_dir(const char* src_arg, const char* tdir_abs) {
    char src_abs[FS_FULL_NAME_MAX + 1];
    char dst[FS_FULL_NAME_MAX + 1];

    if(resolve_abs(src_arg, src_abs, sizeof(src_abs)) != 0) {
        fprintf(stderr, "%s: path too long: '%s'\n", PROG, src_arg);
        g_status = 1;
        return;
    }
    if(join_path(dst, sizeof(dst), tdir_abs, base_name(src_abs)) != 0) {
        fprintf(stderr, "%s: path too long: '%s'\n", PROG, src_arg);
        g_status = 1;
        return;
    }
    move_entry(src_abs, dst, 0);
}

/* Move a single SOURCE onto DEST (DEST is a plain path, not a directory). */
static void move_to_path(const char* src_arg, const char* dst_arg) {
    char src_abs[FS_FULL_NAME_MAX + 1];
    char dst_abs[FS_FULL_NAME_MAX + 1];

    if(resolve_abs(src_arg, src_abs, sizeof(src_abs)) != 0 ||
       resolve_abs(dst_arg, dst_abs, sizeof(dst_abs)) != 0) {
        fprintf(stderr, "%s: path too long\n", PROG);
        g_status = 1;
        return;
    }
    move_entry(src_abs, dst_abs, 0);
}

/* ── help / version ── */

static void try_help(void) {
    fprintf(stderr, "Try '%s --help' for more information.\n", PROG);
}

static void help(void) {
    printf(
"Usage: %s [OPTION]... [-T] SOURCE DEST\n"
"  or:  %s [OPTION]... SOURCE... DIRECTORY\n"
"  or:  %s [OPTION]... -t DIRECTORY SOURCE...\n"
"Rename SOURCE to DEST, or move SOURCE(s) to DIRECTORY.\n"
"Directories are moved whole; no -r option is needed.\n"
"\n"
"      --backup[=CONTROL]         make a backup of each existing destination file\n"
"  -b                             like --backup but does not accept an argument\n"
"  -f, --force                    do not prompt before overwriting\n"
"  -i, --interactive              prompt before overwrite\n"
"  -n, --no-clobber               do not overwrite an existing file\n"
"If more than one of -i, -f, -n is given, only the final one takes effect.\n"
"      --strip-trailing-slashes   remove trailing slashes from each SOURCE\n"
"  -S, --suffix=SUFFIX            override the usual backup suffix\n"
"  -t, --target-directory=DIRECTORY  move all SOURCE arguments into DIRECTORY\n"
"  -T, --no-target-directory      treat DEST as a normal file\n"
"  -u, --update                   move only when SOURCE is newer or DEST is missing\n"
"  -v, --verbose                  explain what is being done\n"
"  -Z                             set SELinux security context (ignored on EwokOS)\n"
"      --help                     display this help and exit\n"
"      --version                  output version information and exit\n"
"\n"
"The backup suffix is '~', unless set with --suffix or SIMPLE_BACKUP_SUFFIX.\n"
"\n"
"Note: EwokOS has no atomic rename; regular files are moved by the libc\n"
"copy+unlink hook and directories by a recursive copy followed by removal\n"
"of the source. Timestamps cannot be stored by the VFS.\n",
    PROG, PROG, PROG);
}

static void version(void) {
    printf("%s (EwokOS coreutils) 1.0\n", PROG);
}

/* ── main ── */

int main(int argc, char** argv) {
    int c;
    int nops;
    char** ops;
    char tdir[FS_FULL_NAME_MAX + 1];
    int into_dir = 0;
    char** srcs = NULL;
    int nsrcs = 0;
    char* src_arg = NULL;
    char* dst_arg = NULL;
    int i;
    const char* suffix_env;

    while((c = getopt_long(argc, argv, "bfinS:t:TuvZ", long_opts, NULL)) != -1) {
        switch(c) {
            case 'b': opt_backup = 1; break;
            case 'f': overwrite_mode = OVERWRITE_DEFAULT; break;
            case 'i': overwrite_mode = OVERWRITE_PROMPT; break;
            case 'n': overwrite_mode = OVERWRITE_NEVER; break;
            case 'S': opt_backup_suffix = optarg; opt_backup = 1; break;
            case 't': opt_target_dir = optarg; break;
            case 'T': opt_no_target_dir = 1; break;
            case 'u': opt_update = 1; break;
            case 'v': opt_verbose = 1; break;
            case 'Z': /* no SELinux context on EwokOS: accepted and ignored */ break;
            case OPT_BACKUP:
                if(optarg != NULL &&
                   (strcmp(optarg, "none") == 0 || strcmp(optarg, "off") == 0))
                    opt_backup = 0;
                else
                    opt_backup = 1;
                break;
            case OPT_STRIP_SLASHES: /* operands are normalized in resolve_abs */ break;
            case OPT_HELP:          help(); return 0;
            case OPT_VERSION:       version(); return 0;
            case '?':
            default:
                if(optopt > 32 && optopt < 127)
                    fprintf(stderr, "%s: invalid option -- '%c'\n", PROG, optopt);
                else
                    fprintf(stderr, "%s: invalid option\n", PROG);
                try_help();
                return 1;
        }
    }

    /* GNU mv honours SIMPLE_BACKUP_SUFFIX unless -S/--suffix was given. */
    suffix_env = getenv("SIMPLE_BACKUP_SUFFIX");
    if(suffix_env != NULL && suffix_env[0] != '\0' && strcmp(opt_backup_suffix, "~") == 0)
        opt_backup_suffix = suffix_env;

    ops = argv + optind;
    nops = argc - optind;

    if(opt_target_dir != NULL && opt_no_target_dir) {
        fprintf(stderr, "%s: cannot combine --target-directory (-t) with "
                        "--no-target-directory (-T)\n", PROG);
        return 1;
    }

    if(opt_target_dir != NULL) {
        struct stat tst;
        if(nops < 1) {
            fprintf(stderr, "%s: missing file operand\n", PROG);
            try_help();
            return 1;
        }
        if(resolve_abs(opt_target_dir, tdir, sizeof(tdir)) != 0 ||
           stat(tdir, &tst) != 0 || !S_ISDIR(tst.st_mode)) {
            fprintf(stderr, "%s: target '%s' is not a directory\n", PROG, opt_target_dir);
            return 1;
        }
        into_dir = 1; srcs = ops; nsrcs = nops;
    } else if(opt_no_target_dir) {
        if(nops < 1) {
            fprintf(stderr, "%s: missing file operand\n", PROG);
            try_help();
            return 1;
        }
        if(nops < 2) {
            fprintf(stderr, "%s: missing destination file operand after '%s'\n", PROG, ops[0]);
            try_help();
            return 1;
        }
        if(nops > 2) {
            fprintf(stderr, "%s: extra operand '%s'\n", PROG, ops[2]);
            try_help();
            return 1;
        }
        into_dir = 0; src_arg = ops[0]; dst_arg = ops[1];
    } else if(nops < 1) {
        fprintf(stderr, "%s: missing file operand\n", PROG);
        try_help();
        return 1;
    } else if(nops < 2) {
        fprintf(stderr, "%s: missing destination file operand after '%s'\n", PROG, ops[0]);
        try_help();
        return 1;
    } else if(nops == 2) {
        /* DEST acts as a directory only when it already exists as one. */
        struct stat dst;
        char dabs[FS_FULL_NAME_MAX + 1];
        if(resolve_abs(ops[1], dabs, sizeof(dabs)) == 0 &&
           stat(dabs, &dst) == 0 && S_ISDIR(dst.st_mode)) {
            into_dir = 1; strcpy(tdir, dabs); srcs = ops; nsrcs = 1;
        } else {
            into_dir = 0; src_arg = ops[0]; dst_arg = ops[1];
        }
    } else {
        struct stat tst;
        if(resolve_abs(ops[nops - 1], tdir, sizeof(tdir)) != 0 ||
           stat(tdir, &tst) != 0 || !S_ISDIR(tst.st_mode)) {
            fprintf(stderr, "%s: target '%s' is not a directory\n", PROG, ops[nops - 1]);
            return 1;
        }
        into_dir = 1; srcs = ops; nsrcs = nops - 1;
    }

    g_buf = (char*)malloc(MV_BUF_SIZE);
    if(g_buf == NULL) {
        fprintf(stderr, "%s: out of memory\n", PROG);
        return 1;
    }

    if(into_dir) {
        for(i = 0; i < nsrcs; i++)
            move_into_dir(srcs[i], tdir);
    } else {
        move_to_path(src_arg, dst_arg);
    }

    free(g_buf);
    return g_status;
}