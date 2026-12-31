.global syscall3_raw
syscall3_raw:
	svc #0
	ret

/* code + 4 args (x0..x4) + a uid out-pointer (x5): the IPC_FAST_BUF folded
   CALL trap. x3 carries the request proto, x4 the reply proto (the kernel
   captures it and blocks the caller inside CALL). The kernel answers with
   the status in x0 and the request uid in x1; the uid is stored through the
   out-pointer after the svc (for the staged-resize GET_RETURN fallback).
   Returns the x0 status. */
.global syscall4_raw2
syscall4_raw2:
	str x5, [sp, #-16]!
	svc #0
	ldr x8, [sp], #16
	cbz x8, 1f
	str x1, [x8]
1:	ret

/* code + 5 args (x0..x5): plain trap, used by SYS_IPC_END fast replies
   (uid in x1, the 4 reply words in x2..x5). */
.global syscall5_raw
syscall5_raw:
	svc #0
	ret

/* code + 7 args (x0..x7): the IPC_FAST call trap. The reply words come
   back in x1..x4, clobbering the arg registers, so the out pointer (arg3,
   x3 - the unused proto_t* slot of a fast SYS_IPC_CALL) is stashed on the
   stack across the svc and the 4 reply words are stored through it after.
   Returns the x0 status. */
.global syscall7_raw
syscall7_raw:
	str x3, [sp, #-16]!
	svc #0
	ldr x8, [sp], #16
	cbz x8, 1f
	str x1, [x8]
	str x2, [x8, #8]
	str x3, [x8, #16]
	str x4, [x8, #24]
1:	ret
