#include <stddef.h>
#include <unistd.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <ewoksys/proc.h>
#include <ewoksys/ipc.h>
#include <ewoksys/core.h>

char* getcwd(char* buf, size_t size) {
    const char* cwd;
    char* result;
    int alloced = 0;

    /* POSIX.1-2008 / GNU extension: getcwd(NULL, 0) allocates a buffer of the
     * exact size and returns it (the caller frees it). The old code rejected
     * this with EINVAL, so portable callers that use the allocate-for-me form
     * (common when the cwd length is unknown) always failed. */
    if(buf == NULL && size == 0) {
        alloced = 1;
    }
    else if(buf == NULL || size == 0) {
        /* buf == NULL with a non-zero size, or a non-NULL buf with size 0, are
         * genuinely invalid. */
        errno = EINVAL;
        return NULL;
    }

    if(!alloced) {
        memset(buf, 0, size);
    }

    proto_t out;
    PF->init(&out);
    if(ipc_call(get_cored_pid(), CORE_CMD_GET_CWD, NULL, &out) != 0) {
        PF->clear(&out);
        if(errno == ENONE)
            errno = EIO;
        return NULL;
    }

    if(proto_read_int(&out) != 0) {
        PF->clear(&out);
        if(errno == ENONE)
            errno = EIO;
        return NULL;
    }

    cwd = proto_read_str(&out);
    if(cwd == NULL) {
        PF->clear(&out);
        errno = EIO;
        return NULL;
    }

    if(alloced) {
        size_t len = strlen(cwd) + 1;
        result = (char*)malloc(len);
        if(result == NULL) {
            PF->clear(&out);
            errno = ENOMEM;
            return NULL;
        }
        memcpy(result, cwd, len);
        PF->clear(&out);
        return result;
    }

    if(strlen(cwd) >= size) {
        PF->clear(&out);
        errno = ERANGE;
        return NULL;
    }

    strncpy(buf, cwd, size-1);
    PF->clear(&out);
    return buf;
}
