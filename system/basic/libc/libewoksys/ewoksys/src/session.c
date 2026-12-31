#include <ewoksys/session.h>
#include <ewoksys/ipc.h>
#include <ewoksys/ipc_serv.h>
#include <ewoksys/ipc_fast.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

static inline int get_sessiond_pid(void) {
    return ipc_serv_get(IPC_SERV_SESSIOND);
}

int session_reload(void);

int session_check(const char* name, const char* passwd, session_info_t* sinfo) {
    int pid = get_sessiond_pid();
    if(pid < 0)
        return -1;

    proto_t in, out;
    PF->init(&out);
    PF->format(&in, "s,s", name, passwd);

    int res = -1;
    if(ipc_call(pid, SESSION_CHECK, &in, &out) == 0) {
        res = proto_read_int(&out);
        if(res == 0) {
            proto_read_to(&out, sinfo, sizeof(session_info_t));
        }
    }

    PF->clear(&in);
    PF->clear(&out);
    return res;
}

int session_get_by_uid(int32_t uid, session_info_t* sinfo) {
    memset(sinfo, 0, sizeof(session_info_t));
    int pid = get_sessiond_pid();
    if(pid < 0)
        return -1;

    proto_t in, out;
    PF->init(&out);
    PF->init(&in)->addi(&in, uid);

    int res = -1;
    if(ipc_call(pid, SESSION_GET_BY_UID, &in, &out) == 0) {
        res = proto_read_int(&out);
        if(res == 0) {
            proto_read_to(&out, sinfo, sizeof(session_info_t));
        }
    }

    PF->clear(&in);
    PF->clear(&out);
    return res;
}

int session_get_by_name(const char* name, session_info_t* sinfo) {
    memset(sinfo, 0, sizeof(session_info_t));
    int pid = get_sessiond_pid();
    if(pid < 0)
        return -1;

    proto_t in, out;
    PF->init(&out);
    PF->init(&in)->adds(&in, name);

    int res = -1;
    if(ipc_call(pid, SESSION_GET_BY_NAME, &in, &out) == 0) {
        res = proto_read_int(&out);
        if(res == 0) {
            proto_read_to(&out, sinfo, sizeof(session_info_t));
        }
    }
    PF->clear(&in);
    PF->clear(&out);
    return res;
}

int session_get_group_by_gid(int32_t gid, session_group_t* ginfo) {
    memset(ginfo, 0, sizeof(session_group_t));
    int pid = get_sessiond_pid();
    if(pid < 0)
        return -1;

    proto_t in, out;
    PF->init(&out);
    PF->init(&in)->addi(&in, gid);

    int res = -1;
    if(ipc_call(pid, SESSION_GET_GROUP_BY_GID, &in, &out) == 0) {
        res = proto_read_int(&out);
        if(res == 0) {
            proto_read_to(&out, ginfo, sizeof(session_group_t));
        }
    }

    PF->clear(&in);
    PF->clear(&out);
    return res;
}

int session_get_group_by_name(const char* name, session_group_t* ginfo) {
    memset(ginfo, 0, sizeof(session_group_t));
    int pid = get_sessiond_pid();
    if(pid < 0)
        return -1;

    proto_t in, out;
    PF->init(&out);
    PF->init(&in)->adds(&in, name);

    int res = -1;
    if(ipc_call(pid, SESSION_GET_GROUP_BY_NAME, &in, &out) == 0) {
        res = proto_read_int(&out);
        if(res == 0) {
            proto_read_to(&out, ginfo, sizeof(session_group_t));
        }
    }
    PF->clear(&in);
    PF->clear(&out);
    return res;
}

int session_set(session_info_t* sinfo) {
    (void)sinfo;
    return session_reload();
}

int session_reload(void) {
    int pid = get_sessiond_pid();
    if(pid < 0)
        return -1;

    /* Register fastpath on aarch64 (ipc_fast_call ORs in IPC_FAST itself);
       on other arches the same API falls back to a legacy proto call whose
       32-byte word reply sessiond's do_session_reload packs - platform
       independent, no arch guard needed here. */
    ewokos_addr_t out[4] = {0, 0, 0, 0};
    if(ipc_fast_call(pid, SESSION_SET, NULL, out) != 0)
        return -1;
    return (int)out[0];
}


#ifdef __cplusplus
}
#endif
