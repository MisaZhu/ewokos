#ifndef IPC_IDL_H
#define IPC_IDL_H

/*
 * Header-only X-macro IDL for EwokOS IPC services (no extra toolchain).
 *
 * A service is a method list; each entry is
 *     X(NAME, class, nin, nout)
 * where NAME is the integer call id (enum/#define), class is
 *     reg  - register fastpath: 4 words each way (nin/nout <= 4, advisory)
 *     buf  - legacy proto_t: fixed-size byte buffers (nin/nout = bytes)
 *
 * Example:
 *     enum { ECHO_REG = 1, ECHO_BUF = 2 };
 *     #define ECHO_METHODS(X) \
 *         X(ECHO_REG, reg, 4, 4) \
 *         X(ECHO_BUF, buf, 4096, 4096)
 *
 *     IPC_IDL_DEFINE_CLIENT(ECHO_METHODS)
 *       -> ECHO_REG_call(pid, in[4], out[4])          (ipc_fast_call)
 *          ECHO_BUF_in_t / ECHO_BUF_out_t fixed buffers
 *          ECHO_BUF_call(pid, &in, &out)              (ipc_call)
 *
 *     IPC_IDL_DEFINE_SERVER(echo, ECHO_METHODS)
 *       -> echo_handlers_t { one handler slot per method }
 *          echo_run(&handlers, p, flags): registers ONE unified entry
 *          (ipc_serv_run_unified). reg handlers have the ABI-neutral shape
 *              int h(int client_pid, const ewokos_addr_t in[4],
 *                    ewokos_addr_t out[4], void* p);
 *          buf handlers keep the proto shape
 *              int h(int client_pid, proto_t* in, proto_t* out, void* p);
 *          The skeleton replies reg methods via ipc_fast_reply on the fast
 *          path and via the out proto on the legacy fallback path, so the
 *          same handlers serve both ABIs (and non-aarch64 builds).
 *
 * Method names must be unique within a translation unit (they name the
 * generated wrappers). Invoke DEFINE_SERVER once per service per TU.
 */

#include <stdint.h>
#include <string.h>
#include <ewoksys/ewokdef.h>
#include <ewoksys/proto.h>
#include <ewoksys/ipc.h>
#include <ewoksys/ipc_fast.h>
#include <ewoksys/ipc_serv.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef int (*ipc_idl_reg_handle_t)(int client_pid, const ewokos_addr_t in[4], ewokos_addr_t out[4], void* p);
typedef int (*ipc_idl_buf_handle_t)(int client_pid, proto_t* in, proto_t* out, void* p);

/* ---------------- client side ---------------- */

#define _IPC_IDL_CLIENT_reg(name, nin, nout) \
    static inline int name##_call(int pid, const ewokos_addr_t in[4], ewokos_addr_t out[4]) { \
        return ipc_fast_call(pid, (name), in, out); \
    }

#define _IPC_IDL_CLIENT_buf(name, nin, nout) \
    typedef struct { uint8_t data[nin]; } name##_in_t; \
    typedef struct { uint8_t data[nout]; } name##_out_t; \
    static inline int name##_call(int pid, const name##_in_t* in, name##_out_t* out) { \
        proto_t ipkg, opkg; \
        PF->init(&ipkg)->add(&ipkg, in->data, (uint32_t)sizeof(in->data)); \
        PF->init(&opkg); \
        int res = ipc_call(pid, (name), &ipkg, &opkg); \
        if(res == 0) { \
            int32_t sz = 0; \
            void* d = proto_read(&opkg, &sz); \
            if(d != NULL && sz >= (int32_t)sizeof(out->data)) \
                memcpy(out->data, d, sizeof(out->data)); \
            else \
                res = -1; \
        } \
        PF->clear(&ipkg); \
        PF->clear(&opkg); \
        return res; \
    }

#define _IPC_IDL_CLIENT(name, cls, nin, nout) _IPC_IDL_CLIENT_##cls(name, nin, nout)
#define IPC_IDL_DEFINE_CLIENT(METHODS) METHODS(_IPC_IDL_CLIENT)

/* ---------------- server side ---------------- */

#define _IPC_IDL_MEMBER_reg(name, nin, nout) ipc_idl_reg_handle_t name;
#define _IPC_IDL_MEMBER_buf(name, nin, nout) ipc_idl_buf_handle_t name;
#define _IPC_IDL_MEMBER(name, cls, nin, nout) _IPC_IDL_MEMBER_##cls(name, nin, nout)

/* fast dispatch: reg methods answer in registers; buf methods are
   legacy-only (a fast call to one just ENDs, aborting the task) */
#define _IPC_IDL_FAST_CASE_reg(name, nin, nout) \
        case (name): { \
            ewokos_addr_t idl_in[4] = {w0, w1, w2, w3}; \
            ewokos_addr_t idl_out[4] = {0, 0, 0, 0}; \
            if(h->name != NULL) \
                h->name(client_pid, idl_in, idl_out, p); \
            ipc_fast_reply(uid, idl_out[0], idl_out[1], idl_out[2], idl_out[3]); \
            break; \
        }
#define _IPC_IDL_FAST_CASE_buf(name, nin, nout)
#define _IPC_IDL_FAST_CASE(name, cls, nin, nout) _IPC_IDL_FAST_CASE_##cls(name, nin, nout)

/* legacy dispatch: reg methods arrive as a 32-byte packed payload (the
   non-aarch64 fallback), buf methods keep their proto buffers */
#define _IPC_IDL_LEGACY_CASE_reg(name, nin, nout) \
        case (name): { \
            ewokos_addr_t idl_in[4] = {0, 0, 0, 0}; \
            ewokos_addr_t idl_out[4] = {0, 0, 0, 0}; \
            proto_read_to(in, idl_in, (int32_t)sizeof(idl_in)); \
            if(h->name != NULL) \
                h->name(from_pid, idl_in, idl_out, p); \
            PF->add(out, idl_out, (uint32_t)sizeof(idl_out)); \
            break; \
        }
#define _IPC_IDL_LEGACY_CASE_buf(name, nin, nout) \
        case (name): \
            if(h->name != NULL) \
                h->name(from_pid, in, out, p); \
            break;
/* buf-class client wrappers ride the folded-wait IPC_FAST_BUF fast path
   automatically on aarch64 (libc ipc_call captures the reply buffer at CALL
   time); the server side is unchanged - no macro migration needed. */
#define _IPC_IDL_LEGACY_CASE(name, cls, nin, nout) _IPC_IDL_LEGACY_CASE_##cls(name, nin, nout)

#define IPC_IDL_DEFINE_SERVER(svc, METHODS) \
    typedef struct { \
        METHODS(_IPC_IDL_MEMBER) \
    } svc##_handlers_t; \
    static svc##_handlers_t _##svc##_handlers; \
    static void svc##_fast_entry(uint32_t uid, void* p, \
            ewokos_addr_t w0, ewokos_addr_t w1, ewokos_addr_t w2, ewokos_addr_t w3, \
            int32_t call_id, int32_t client_pid) { \
        const svc##_handlers_t* h = &_##svc##_handlers; \
        switch(call_id & IPC_NON_RETURN_MASK & ~IPC_FAST & ~IPC_FAST_BUF) { \
            METHODS(_IPC_IDL_FAST_CASE) \
            default: break; \
        } \
        ipc_serv_fast_end(); \
    } \
    static void svc##_legacy_entry(int from_pid, int cmd, proto_t* in, proto_t* out, void* p) { \
        const svc##_handlers_t* h = &_##svc##_handlers; \
        switch(cmd) { \
            METHODS(_IPC_IDL_LEGACY_CASE) \
            default: break; \
        } \
    } \
    static inline int svc##_run(const svc##_handlers_t* handlers, void* p, int flags) { \
        _##svc##_handlers = *handlers; \
        return ipc_serv_run_unified(svc##_fast_entry, svc##_legacy_entry, NULL, p, flags); \
    }

#ifdef __cplusplus
}
#endif

#endif