#ifndef EWOKSYS_IPC_USER_H
#define EWOKSYS_IPC_USER_H
#include <ewoksys/ipc_msg.h>
#include <ewoksys/ipc_buffer.h>
int mbx_user_call(uint32_t op, uint64_t handle, void* data);
int mbx_user_buffer_alloc(size_t size, ipc_buffer_t* out);
int mbx_user_buffer_free(ipc_mem_t handle);
int mbx_user_buffer_info(ipc_mem_t handle, ipc_buffer_t* out);
#endif
