#include <stddef.h>
#include <unistd.h>
#include <sys/errno.h>
#include <ewoksys/syscall.h>
#include <ewoksys/ipc.h>
#include <ewoksys/proc.h>
#include <ewoksys/core.h>
#include <ewoksys/vfs.h>
#include <ewoksys/vfsc.h>

int chdir(const char* path) {
    proto_t in, out;
    if(path == NULL || path[0] == 0) {
        errno = ENOENT;
        return -1;
    }
    /* cored keeps the name as given, so a relative path has to be expanded
     * against the current cwd first (git -C, sh -c, ...). */
    char fullname[FS_FULL_NAME_MAX+1];
    if(path[0] != '/') {
        vfs_fullname(path, fullname, FS_FULL_NAME_MAX);
        fullname[FS_FULL_NAME_MAX] = 0;
        path = fullname;
    }

    /*
     * The directory is looked up here, not by cored: cored serves one
     * request at a time and must not wait for vfsd on a client's behalf.
     * Same check it used to make - the name exists and may be entered.
     */
    fsinfo_t info;
    PF->init(&out);
    PF->init(&in)->adds(&in, path);
    int res = ipc_call(get_vfsd_pid(), VFS_GET_BY_NAME, &in, &out);
    PF->clear(&in);
    if(res != 0 || proto_read_int(&out) == 0 ||
            proto_read_to(&out, &info, sizeof(fsinfo_t)) != (int32_t)sizeof(fsinfo_t)) {
        PF->clear(&out);
        errno = ENOENT;
        return -1;
    }
    PF->clear(&out);
    if(vfs_check_access(getpid(), &info, X_OK) != 0) {
        errno = EPERM;
        return -1;
    }

    PF->init(&out);
    PF->init(&in)->adds(&in, path);
    res = ipc_call(get_cored_pid(), CORE_CMD_SET_CWD, &in, &out);
    PF->clear(&in);
    if(res == 0) {
        res = proto_read_int(&out);
        if(res != 0)
            errno = proto_read_int(&out);
    }
    PF->clear(&out);
    return res;
}
