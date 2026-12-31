# Appendix: Glossary of Technical Terms

> Language: **English** | [中文](99-glossary.zh.md)
>
> This table collects all abbreviations and technical terms appearing in the
> tutorial. Each entry gives: **full name → meaning → a one-sentence
> explanation → the chapter where it first appears**.
> When you meet an unfamiliar word in the text, come back here; it also
> works as a handbook.

## 1. Hardware and Buses

| Term | Full name | Meaning and explanation | Appears in |
|---|---|---|---|
| **UART** | Universal Asynchronous Receiver/Transmitter | A universal asynchronous transceiver — the "serial port". Sends/receives characters bit by bit at a fixed baud rate; needs no clock line, only TX/RX/GND. | Ch. 02/03 |
| **MMIO** | Memory-Mapped I/O | Memory-mapped I/O. Device control registers are mapped to a memory address range; reading/writing those addresses operates the hardware — ARM's standard way of controlling peripherals. | Ch. 03 |
| **GPIO** | General Purpose Input/Output | General-purpose I/O pins, software-configurable as input or output. The UART's TX/RX are multiplexed from two GPIOs. | Ch. 02 |
| **FIFO** | First In First Out | A first-in-first-out buffer. The UART's TX and RX each carry a small FIFO so the CPU doesn't wait byte by byte. | Ch. 03 |
| **Baud rate** | — | The number of bits a serial port transfers per second. Uniformly 115200 in this tutorial. | Ch. 02 |
| **SD / SDHC** | Secure Digital | Secure Digital cards, the Pi's storage medium, read/written in 512-byte sectors. | Ch. 10 |
| **EMMC** | Embedded MultiMediaCard | The embedded multimedia card controller — the controller the SD card hangs off on the Pi2/Pi3. | Ch. 10 |
| **Mailbox** | — | The hardware message queue between the Pi's CPU and GPU, used to request the framebuffer, query clocks, etc. | Ch. 13 |
| **Framebuffer** | — | A piece of memory storing pixel colors row by row; writing to it displays. | Ch. 13 |
| **DMA** | Direct Memory Access | A hardware engine moving data between memory and devices without going through the CPU. | Ch. 09/13 |
| **Timer** | — | Produces interrupts periodically; the operating system's source of "time". | Ch. 06 |
| **IRQ / FIQ** | Interrupt Request / Fast Interrupt Request | ARM's two classes of hardware interrupts. | Ch. 06 |
| **GIC** | Generic Interrupt Controller | ARM's standard interrupt-dispatch hardware, arbitrating and routing interrupts to the cores. | Ch. 06 |
| **EOI** | End Of Interrupt | The signal that must be sent to the controller after handling an interrupt, or that interrupt won't be reported again. | Ch. 06 |
| **Watchdog** | — | A watchdog timer; resets the system if not fed in time. EwokOS uses it as a backstop for "IPC service hung". | Ch. 09 |

## 2. CPU Architecture and Run States

| Term | Full name | Meaning and explanation | Appears in |
|---|---|---|---|
| **AArch64 / ARMv8** | — | ARM's 64-bit architecture. This tutorial's main target (Pi3/Pi4). | Ch. 01 |
| **EL0~EL3** | Exception Level 0~3 | ARM's four privilege levels. EL0 = user mode, EL1 = kernel (OS), EL2 = virtualization, EL3 = secure monitor. | Ch. 04 |
| **SPSR / ELR** | Saved Program Status Register / Exception Link Register | Automatically save the scene and record the return address when an exception occurs. | Ch. 04 |
| **VBAR** | Vector Base Address Register | Points at the exception vector table. | Ch. 04 |
| **eret** | Exception Return | The exception-return instruction: restores the scene and goes back to the code that triggered the exception (or into user mode). | Ch. 04 |
| **svc** | Supervisor Call | The syscall instruction — the only entrance for user mode to deliberately trap into the kernel. | Ch. 08 |
| **AAPCS64** | ARM Architecture Procedure Call Standard | ARM's 64-bit calling convention: arguments in x0~x7, the return value in x0. | Ch. 03 |
| **LR / FP** | Link Register / Frame Pointer | The link register (x30, holds the return address) / the frame pointer (x29, marks the stack frame). | Ch. 03 |
| **context** | — | The complete register snapshot of an execution flow; the basic unit of scheduling and switching. | Ch. 07 |
| **SMP** | Symmetric Multi-Processing | Multiple peer CPU cores running simultaneously. The Pi3/Pi4 has 4 cores. | Ch. 07 |

## 3. Memory Management

| Term | Full name | Meaning and explanation | Appears in |
|---|---|---|---|
| **MMU** | Memory Management Unit | The hardware inside the CPU that translates virtual addresses into physical ones. | Ch. 05 |
| **VA / PA** | Virtual / Physical Address | Virtual address / physical address. | Ch. 05 |
| **Page** | — | The smallest unit of memory management; fixed 4KB on ARM32/x86/RISC-V, selectable 4/16/64KB on AArch64 (raspi5/8gen3/orin/machine.virt use 16KB, raspix is limited to 4KB). | Ch. 05 |
| **Page Table** | — | The translation table recording "virtual page → physical page + permissions", maintained by the kernel. | Ch. 05 |
| **PTE** | Page Table Entry | One mapping record of "virtual page → physical page", with permission and attribute bits. | Ch. 05 |
| **TLB** | Translation Lookaside Buffer | The page-table translation cache; the hardware caches recent translations for speed. | Ch. 05 |
| **TTBR0/TTBR1** | Translation Table Base Register | Page-table base registers. TTBR0 handles low addresses (user), TTBR1 handles high addresses (kernel). | Ch. 05 |
| **SCTLR** | System Control Register | Contains the bits switching the MMU/caches on and off. | Ch. 05 |
| **MAIR** | Memory Attribute Indirection Register | Defines attributes like "cacheable memory / device memory". | Ch. 05 |
| **CoW** | Copy-On-Write | At fork, parent and child share physical pages; only the one who writes first triggers a copy — implemented with page reference counts. | Ch. 05/07 |
| **page reference count** | — | The `_pages_ref` array, recording how many page tables reference each physical page — the basis of CoW. | Ch. 05 |
| **kalloc** | — | The kernel's physical-page allocator, in units of physical pages (PAGE_SIZE), also managing 1KB small blocks. | Ch. 05 |
| **kmalloc** | — | The kernel heap, allocating small objects of any size, like userland malloc. | Ch. 05 |
| **shm** | Shared Memory | Two processes mapping the same physical page, for zero-copy transfer of big data. | Ch. 09/13 |
| **page fault** | — | The exception triggered by accessing an unmapped virtual page; the kernel uses it to allocate physical pages on demand. | Ch. 05 |

## 3b. Cache & Coherency

| Term | Full name | Meaning and explanation | Appears in |
|---|---|---|---|
| **D-cache / I-cache** | Data / Instruction Cache | The separate data and instruction caches; a byte written to D-cache is not automatically seen by an I-cache fetch. | Ch. 23 |
| **Clean** | — | Write a dirty cache line back to the next level but keep it cached. | Ch. 23 |
| **Invalidate** | — | Drop a cache line without writing it back (dirty data is lost). | Ch. 23 |
| **Flush** | — | Clean + invalidate: write back and drop the line. | Ch. 23 |
| **PoU** | Point of Unification | The point where D-cache, I-cache and the walker agree; code is cleaned here for instruction fetch. | Ch. 23 |
| **PoC** | Point of Coherency | The point where all observers (CPU, DMA, cores) see the same bytes; device data is flushed here. | Ch. 23 |
| **set/way** | — | Addressing cache lines geometrically by set and way; the only way to hit the whole cache, slow and working-set-destroying. | Ch. 23 |
| **by VA** | by Virtual Address | Operating on one cache line at a time by address; cheap and surgical, used by hot paths. | Ch. 23 |
| **ASID** | Address Space Identifier | A tag on TLB entries letting each space keep its own warm entries, so a switch needs no TLBI. | Ch. 23 |
| **nG** | non-global | A PTE bit marking user pages as ASID-tagged rather than global. | Ch. 23 |
| **inner-shareable (IS)** | — | The broadcast domain for cache/TLB maintenance on SMP; the `is` suffix on `tlbi`/`ic` ops. | Ch. 23 |
| **MESI** | Modified/Exclusive/Shared/Invalid | The x86 hardware cache-coherence protocol; makes ARM-style software clean/invalidate unnecessary. | Ch. 23 |
| **wbinvd** | Write Back and Invalidate Cache | The x86 whole-cache flush; degraded to `mfence` in EwokOS except for MTRR/PAT changes. | Ch. 23 |

## 4. Processes and Scheduling

| Term | Full name | Meaning and explanation | Appears in |
|---|---|---|---|
| **process** | — | A running program instance = code + data + context. | Ch. 07 |
| **pid / uid / uuid** | process/user id, universal unique id | Process number / user number / globally unique identifier (pids get reused; uuids don't). | Ch. 07 |
| **READY/RUNNING/BLOCK/SLEEP/ZOMBIE** | — | The process state machine: ready / running / blocked / sleeping / zombie. | Ch. 07 |
| **fork** | — | Duplicates the current process into a child, returning twice (the parent gets the child's pid, the child gets 0). | Ch. 07 |
| **exec** | — | Replaces the current process's code and data with a new program. | Ch. 11 |
| **scheduler** | — | Decides which process gets the CPU next. EwokOS uses simple round-robin. | Ch. 07 |
| **context switch** | — | The procedure of saving one process's registers and loading another's. | Ch. 07 |
| **zombie** | — | A process that has exited but not yet been reaped by its parent; occupies a process-table slot. | Ch. 07 |
| **context hijacking** | — | In single-task IPC mode, the kernel directly borrows the service process's main context to execute a callback. | Ch. 09 |

## 4b. SMP Locking & RCU

| Term | Full name | Meaning and explanation | Appears in |
|---|---|---|---|
| **BKL** | Big Kernel Lock | One global spinlock serializing every kernel entry. EwokOS keeps it: microkernel critical sections are microsecond-scale, so contention is low. | Ch. 33 |
| **RCU** | Read-Copy-Update | Readers dereference published pointers locklessly; writers defer freeing the old version until every core passes a quiescent state. EwokOS ships a small "RCU-lite". | Ch. 33 |
| **QS** | Quiescent State | A point where a core provably holds no RCU-protected reference: context switch, return to user, idle entry. | Ch. 33 |
| **grace period** | — | The window from un-publication until every core has reported a QS; deferred frees wait for it. EwokOS uses a generation counter advanced by the 1Hz zombie sweep. | Ch. 33 |
| **call_rcu** | — | Queues a callback to free an object after one grace period; on UP builds it runs immediately. | Ch. 33 |
| **expedited rendezvous** | — | stop-machine-lite: IPI every core to a park point (local TLB flush + generation-stamped ack) so the initiator can retarget PTEs safely — unlocks SMP page compaction. The generation stamp invalidates stale acks across back-to-back quanta (no ABA race). | Ch. 33 |
| **TLB shootdown** | — | Cross-core TLB invalidation after a mapping change. The full `flush_tlb()` uses IPI/SBI remote fences; inside the rendezvous only `flush_tlb_local()` is legal, or parked cores deadlock it. | Ch. 23/33 |
| **klockstat** | — | Guest tool over `SYS_KLOCK_STATS`: BKL acquire/contention counts, wait/hold totals, longest hold with its syscall site, log2-usec hold histogram; `-r` resets, `-w` measures a window. | Ch. 33 |
| **compaction quantum** | — | One work-budgeted slice of the restartable compaction scan (validation checks + `page_move` attempts); the BKL and rendezvous are dropped between quanta so a large evacuation never stalls other cores for its whole duration. | Ch. 33 |
| **reserve partition** | — | The page free list split into [general \| shm-reserve \| dma-reserve]: general allocation drains general RAM first, shm-reserve next, dma-reserve last, so unmovable kernel pages stay out of the ranges where compaction must win windows. | Ch. 05/33 |
| **page-table pool** | — | A fixed physical region carved at boot (`kalloc_pt_pool_init`) serving all page-table pages via `kalloc_page_table`/`kfree_page_table`; tables are unmovable (referenced by TABLE descriptors, refs==0), so keeping them in one region keeps shm/dma compaction windows winnable. Falls back to `kalloc_page` when drained. | Ch. 05/07/33 |

## 5. IPC and the Microkernel

| Term | Full name | Meaning and explanation | Appears in |
|---|---|---|---|
| **IPC** | Inter-Process Communication | The microkernel's core mechanism. | Ch. 09 |
| **RPC** | Remote Procedure Call | IPC's "request-reply" model is a localized RPC. | Ch. 09 |
| **proto_t** | protocol | EwokOS's IPC data-packing structure: variable-length, self-describing, copyable across processes. | Ch. 09 |
| **ipc_task_t** | — | One IPC request's slot in the kernel, with caller info, arguments, and state. | Ch. 09 |
| **ipc_server_t** | — | A service process's IPC state: the entry address, the task-slot array, the wait queue, the thread pool. | Ch. 09 |
| **call_id** | — | The IPC command number, identifying which function of the service is being called. | Ch. 09 |
| **IPC_LAZY / IPC_NON_RETURN** | — | Call modifier bits: lazy scheduling / no return value needed (one-way notification). | Ch. 09 |
| **IPC_MULTI_TASK / MULTI_CORE** | — | The multithreaded/multicore service flags, deciding that requests are handled concurrently with a thread pool. | Ch. 09 |
| **IPC_FAST** | — | Register-argument rendezvous fastpath: 4 request words ride in the syscall registers, the reply is written back into the caller's registers — zero payload copy, same-core direct handoff (aarch64). | Ch. 09 |
| **IPC_FAST_BUF / IPC_NO_FAST_BUF** | — | Folded-wait synchronous fastpath: the reply is single-copied into the client buffer captured at CALL time, GET_RETURN folded into CALL / the per-call opt-out flag. | Ch. 09 |
| **single-task service** | — | A service where the kernel hijacks the main context to handle requests serially (like most drivers). | Ch. 09 |
| **thread pool** | — | A set of worker threads a multithreaded service hatches on demand and reuses. | Ch. 09 |
| **microkernel** | — | The kernel keeps only minimal functionality (scheduling/memory/interrupts/IPC); everything else lives in userland. | Ch. 01 |
| **monolithic kernel** | — | The traditional architecture where drivers and filesystems are compiled into the kernel (like Linux). | Ch. 01 |
| **userland driver** | — | A driver running as an ordinary process, serving others via IPC. | Ch. 01/09 |
| **capability** | — | A ticket of "object type + rights bits + object identifier"; a process may perform the corresponding privileged operation only by holding it — the microkernel's fine-grained permission mechanism. | Ch. 21 |
| **cnode** | capability node | Each process's capability table (64 slots); the kernel checks tickets slot by slot on privileged operations. | Ch. 21 |
| **CAP_ROOT** | — | The root-authority master ticket; holding it passes every capability check directly. Only issued to kernel processes and trust boundaries like login. | Ch. 21 |
| **CAP_SHM** | — | Owner-minted ticket on a live shm segment (id + instance uuid); the holder attaches via SYS_PROC_SHM_MAP_CAP, W selects a writable view. | Ch. 21 |
| **mint / grant / revoke** | — | The three syscalls for minting / forwarding / revoking capabilities; minting is centralized in CAP_ROOT, forwarding can only attenuate, and what's given is a copy. | Ch. 21 |
| **cap.json** | — | The declarative permission policy under `/etc`: init pours it into the kernel, and the kernel automatically grants caps by matching cmd on every exec. | Ch. 21 |
| **Principle of Least Privilege** | — | Every component gets only the minimum permissions necessary for its job, so the damage from a failure is also fenced into the minimum range. | Ch. 21 |

## 6. Filesystems

| Term | Full name | Meaning and explanation | Appears in |
|---|---|---|---|
| **VFS** | Virtual File System | The abstraction layer unifying "everything is a file" (path → service). | Ch. 10 |
| **inode** | index node | A file's "dossier": size, permissions, data-block pointers — not including the filename. | Ch. 10 |
| **ext2 / ext3** | Second/Third Extended filesystem | The classic Linux filesystem formats. EwokOS uses them to organize the SD card. | Ch. 10 |
| **superblock** | — | A filesystem's global metadata: block size, inode count, the magic number, etc. | Ch. 10 |
| **block group** | — | The management unit ext2 divides a disk into; each contains bitmaps, an inode table, and data blocks. | Ch. 10 |
| **block bitmap / inode bitmap** | — | Bit arrays marking which blocks / inodes are occupied. | Ch. 10 |
| **directory entry** | — | A "filename → inode number" record inside a directory file. | Ch. 10 |
| **sector** | — | The smallest unit of block-device read/write; 512 bytes for SD cards. | Ch. 10 |
| **block** | — | The smallest unit of filesystem read/write; often 1KB/4KB for ext2. | Ch. 10 |
| **MBR / GPT** | Master Boot Record / GUID Partition Table | Two disk partition-table formats, recording where partitions start. | Ch. 10 |
| **mount point** | — | Attaching a filesystem service to a node of the directory tree. | Ch. 10 |
| **vfsd / sdfsd / ramfsd** | — | The router / the SD-ext2 service / the RAM-disk service. | Ch. 10 |

## 7. Graphics and Windows

| Term | Full name | Meaning and explanation | Appears in |
|---|---|---|---|
| **graph_t** | — | The canvas structure: a pixel buffer (often shared memory) + width/height + a clip region. | Ch. 13 |
| **g2d** | 2D Graphics Engine | 2D graphics acceleration, handing fills/bitmap copies to a dedicated engine. | Ch. 13 |
| **blt / blit** | Block Transfer | Copying a block of pixels from a source canvas to a destination canvas. | Ch. 13 |
| **compositing** | — | The process of stacking multiple window canvases by layer into the final screen image. | Ch. 13 |
| **xserverd** | — | The X-style window server: maintains the window tree, composites, and dispatches input events. | Ch. 13 |
| **xwm** | X Window Manager | The window manager — an independent userland process handling title bars, borders, dragging, and themes. | Ch. 13, 20 |
| **mechanism vs policy** | — | Stable rules (compositing/dispatch) stay in the server; changeable looks (decorations/themes) go to the replaceable xwm. | Ch. 20 |
| **wsr / winr** | Workspace / Window Rect | The workspace rect (where the app draws) / the window outer-frame rect (including title bar, borders, shadow; computed by xwm). | Ch. 20 |
| **frame_g** | Frame Graph | Each window's decoration-layer shared-memory canvas, on which xwm draws the title bar/buttons/borders. | Ch. 20 |
| **frame areas (hot zones)** | — | The hit-test rectangles for the title bar, close/maximize/minimize buttons, and resize corner — computed by xwm, cached by xserverd. | Ch. 20 |
| **theme** | — | A window-appearance style pack (ewokwm, misawm, openlook, etc.), chosen by the `"theme"` key in `/etc/x/x.json`. | Ch. 13 |
| **ARGB** | Alpha-Red-Green-Blue | 32 bits per pixel: 8 bits of alpha + three color channels. | Ch. 13 |
| **font rendering** | — | Turning character outlines into pixel rasters, provided by the fontd service. | Ch. 13 |

## 7b. GPU & Compute

| Term | Full name | Meaning and explanation | Appears in |
|---|---|---|---|
| **BSP** | Board Support Package | The per-machine library/code layer that brings a specific board's silicon up; in EwokOS each GPU family has its own BSP under `hardwares/<vendor>/<hw>`. | Ch. 27/28 |
| **V3D** | — | Broadcom VideoCore's 3D/compute block; versions 2.1 (Pi 3), 4.2 (Pi 4), 7.1 (Pi 5). | Ch. 27 |
| **QPU** | — | The V3D's SIMD vector processing unit; kernels are QPU instruction streams. | Ch. 27 |
| **CSD** | Compute Shader Dispatch | The V3D 4.2+ mechanism that launches compute kernels (used for all Pi 5 GPU work). | Ch. 27 |
| **SRQ** | — | The V3D 2.1-era QPU launcher (Pi 3 path). | Ch. 27 |
| **GMU** | Graphics Management Unit | Adreno's on-GPU management microcontroller, booted over RPMh power domains. | Ch. 27 |
| **CP** | Command Processor | Adreno's front-end command processor; the driver owns its ring and submits IBs. | Ch. 27/28 |
| **RPMh** | Resource Power Manager hardened | Qualcomm's power-domain/clock resource manager firmware interface. | Ch. 27 |
| **NIR** | New Intermediate Representation | mesa's compiler IR; the shared front end lowers GLSL to NIR, each machine back end consumes it. | Ch. 27 |
| **ir3** | — | mesa freedreno's shader compiler back end for Adreno (a6xx target). | Ch. 27/28 |
| **SASS** | Shader ASSembly | NVIDIA's native GPU machine instruction set (sm_87 on GA10B). | Ch. 27 |
| **cubin** | CUDA binary | An ELF container of compiled NVIDIA GPU code (SASS) plus kernel metadata. | Ch. 27/28 |
| **PTX** | Parallel Thread Execution | NVIDIA's virtual ISA; KUDA deliberately does not JIT it — the operator set is closed, so compile offline with `kudacc` or `nvcc -cubin` (Ch. 31; GA10B, raspi5 and Adreno 690 board-verified). | Ch. 28/31 |
| **JIT** | Just-In-Time compilation | Compiling at load/run time instead of ahead of time. | Ch. 28 |
| **QMD** | Queue Meta Data | The NVIDIA launch descriptor (v3.0 on GA10B) describing grid/block/params for a compute launch. | Ch. 27/28/32 |
| **CUDA Graph** | — | A recorded set of kernel launches and their dependencies, replayed with one call; KUDA implements the `cuGraph*` driver-API surface (`kuGraph*`) with kernel/empty nodes only. | Ch. 32 |
| **graph instantiation / exec** | — | Turning a built/captured graph into a replayable object (`kuGraphInstantiate` → `CUgraphExec`): topological order + backend pre-build; `kuGraphLaunch` replays the exec. | Ch. 32 |
| **stream capture** | — | Recording launches into a graph instead of submitting them (`kuStreamBeginCapture`/`EndCapture`); in KUDA a single flag check at `kuLaunchKernel`, with event fork/join. | Ch. 32 |
| **doorbell** | — | The register write that tells the GPU new work is queued; a KUDA graph exec on GA10B rings it **once for the whole batch** (`defer_doorbell`). | Ch. 27/32 |
| **QMD template** | — | A per-node QMD + cb0 image pre-built at graph instantiation on GA10B; exec copies it into a queue slot and patches only the cb0 address and release payload. | Ch. 32 |
| **CE** | Copy Engine | NVIDIA's DMA copy engine; blits without GR falcons. | Ch. 27 |
| **VIC** | Video Image Compositor | Tegra's separate 2D engine (fill/blit/scale/rotate), integrated into xwin. | Ch. 27 |
| **GMMU** | Graphics Memory Management Unit | The GPU's MMU; GA10B has a real one (v2), VideoCore has none (physical addresses). | Ch. 27 |
| **SM** | Streaming Multiprocessor | NVIDIA's compute cluster unit (GA10B: 8 SMs). | Ch. 27/28 |
| **GPC / TPC** | Graphics / Texture Processing Cluster | NVIDIA's hierarchy above SMs (GA10B: 1 GPC / 4 TPC). | Ch. 27 |
| **UAV** | Unordered Access View | A read/write buffer binding for compute shaders (Adreno SSBO-style descriptors). | Ch. 27 |
| **CB0** | Constant Bank 0 | The first constant bank; on Adreno identity-mapped (`pa == iova`), on NVIDIA holds launch params at 0x160. | Ch. 27/28 |
| **IB** | Indirect Buffer | A GPU command buffer referenced by the ring; chained IBs batch several launches into one submission. | Ch. 28 |
| **SSBO** | Shader Storage Buffer Object | GLSL compute's read/write buffer binding. | Ch. 28 |
| **warp** | — | NVIDIA's 32-thread scheduling unit; Adreno's wave is 64 (KUDA reports warp size 64 there). | Ch. 28 |
| **occupancy** | — | How many blocks/warps fit per SM given register/shared-memory footprints; the `kuOccupancy*` API. | Ch. 28 |
| **NDRange** | N-Dimensional Range | OpenCL's grid of work-items; one GPU dispatch per NDRange. | Ch. 27 |
| **KUDA** | — | EwokOS's CUDA-driver-API-compatible layer (`ku*`/`KU_*` prefix, `CU*` types kept). | Ch. 28 |
| **PyTorch subset** | — | EwokOS's inference-first torch-compatible API (`projects/PyTorch`): tensors/nn/npz I/O dispatching through KUDA. | Ch. 29 |
| **libtorch.a** | — | The subset's C core: tensor lifecycle/views, CPU ops, KUDA device glue, op→kernel dispatch. | Ch. 29 |
| **_torch** | — | The static CPython builtin extension exposing the torch C core (no dlopen in this port). | Ch. 29 |
| **npz** | NumPy Zip archive | Uncompressed zip of `.npy` members; the subset's save/load format (never pickle). | Ch. 29 |
| **GEMV** | General Matrix-Vector multiply | The bandwidth-bound core operation of LLM decode. | Ch. 28 |
| **RMSNorm** | Root Mean Square Normalization | The normalization layer used by Llama-style models. | Ch. 28 |
| **RoPE** | Rotary Position Embedding | Position encoding applied by rotating query/key pairs. | Ch. 28 |
| **SiLU** | Sigmoid Linear Unit | The activation x·sigmoid(x), used in Llama MLPs. | Ch. 28 |
| **GQA** | Grouped-Query Attention | Attention variant sharing key/value heads across query heads. | Ch. 28 |
| **LLM** | Large Language Model | Transformer text models; KUDA's operator set runs their decode on Adreno 690. | Ch. 27/28 |
| **tok/s** | tokens per second | Decode throughput measure. | Ch. 28 |
| **Q4_K_M / Q6_K** | — | llama.cpp K-quant weight formats (4/6-bit, mixed per-tensor precision). | Ch. 28/29/30 |
| **vLLM subset** | — | EwokOS's vLLM-compatible serving layer (`projects/vLLM`): continuous-batching engine + OpenAI-compatible HTTP server over the torch subset. | Ch. 30 |
| **_vllm** | — | Static CPython builtin bridging `projects/llm`'s GGUF parse/dequantize and tokenizer C libraries into the vllm package. | Ch. 30 |
| **GGUF** | GPT-Generated Unified Format | llama.cpp's model container: metadata + tensors (incl. K-quants); one of the vLLM loading formats. | Ch. 30 |
| **safetensors** | — | HuggingFace's tensor container (JSON header + raw data, no pickle); one of the vLLM loading formats. | Ch. 30 |
| **KV cache** | Key/Value cache | Per-token attention keys/values cached so decode never recomputes the prefix. | Ch. 30 |
| **paged KV / block table** | — | KV cache split into fixed-size blocks; a block table maps logical blocks to ref-counted physical ones, enabling CoW sharing and prefix caching. | Ch. 30 |
| **continuous batching** | — | Mixing prefill and decode in one engine step so new requests join the running batch without waiting. | Ch. 30 |
| **prefill / decode** | — | The prompt-processing phase (all prompt tokens at once) vs the token-by-token generation phase. | Ch. 30 |
| **SSE** | Server-Sent Events | HTTP streaming of `data:` lines; the OpenAI `"stream": true` wire format, terminated by `data: [DONE]`. | Ch. 30 |
| **FCFS** | First Come, First Served | The vLLM subset's scheduling order. | Ch. 30 |
| **SGLang subset** | — | EwokOS's SGLang-compatible serving layer (`projects/SGLang`): RadixAttention prefix cache + cache-aware scheduler + `Engine`/`launch_server`, pure Python importing the vllm package. | Ch. 34 |
| **RadixAttention** | — | SGLang's KV prefix cache: a radix tree over token ids sharing computed pages across requests and turns, with lock refs and LRU eviction; the EwokOS tree is page-granular. | Ch. 34 |
| **LPM** | Longest Prefix Match | The SGLang subset's cache-aware admission order: longest cached prefix first, FCFS breaks ties. | Ch. 34 |
| **retract preemption** | — | Returning a running request to the waiting queue when pages run out, keeping its computed full pages cached so re-admission hits its own prefix. | Ch. 34 |
| **chunked prefill** | — | Budgeting a long prompt's prefill across several engine steps instead of one giant step. | Ch. 34 |
| **WPR** | Write Protected Region | The secure carve-out GA10B firmware boots from (WPR1). | Ch. 27 |
| **PMU** | Power Management Unit | GA10B's power microcontroller running an RTOS; its dmesg ring must be acked. | Ch. 27 |
| **FECS / GPCCS** | Front End / GPC Context Switch | The GR falcon microcontrollers handling context switch, HS-signed at boot. | Ch. 27 |
| **ACR-GSP** | Access Control Region – GPU System Processor | NVIDIA's secure-boot path lifting the GPU out of reset. | Ch. 27 |
| **BPMP** | Boot and Power Management Processor | Tegra's boot/power coprocessor controlling GPU clocks/resets. | Ch. 27 |

## 8. General Concepts

| Term | Full name | Meaning and explanation | Appears in |
|---|---|---|---|
| **ELF** | Executable and Linkable Format | The program binary format common to Linux/Unix. | Ch. 07 |
| **BSS** | Block Started by Symbol | The uninitialized global-data segment; zeroed at load time and taking no space in the image. | Ch. 03 |
| **linker script (lds)** | — | The config file telling the linker where in memory each section goes. | Ch. 03 |
| **cross-compiling** | — | Compiling on one kind of machine (e.g. a Mac) a program that runs on another (ARM). | Ch. 02 |
| **toolchain** | — | The collection of cross-compiler + assembler + linker (e.g. aarch64-none-elf-gcc). | Ch. 02 |
| **QEMU** | Quick Emulator | The open-source hardware emulator, running the system without a real machine. | Ch. 02 |
| **rootfs** | Root Filesystem | The root filesystem image, containing all of the system's files, flashed into the SD card. | Ch. 12 |
| **init** | — | Process number 0 (EwokOS's process numbering starts from 0), the ancestor of all user processes, responsible for bringing up the whole system. | Ch. 11 |
| **shell** | — | The command-line interpreter, reading user input and executing commands. | Ch. 11 |
| **spinlock** | — | A busy-waiting mutex, suited to the kernel's short critical sections (especially under SMP). | Ch. 07/09 |
| **critical section** | — | A code segment only one execution flow may enter at a time. | Ch. 07 |
| **atomic operation** | — | An operation that cannot be interrupted — either fully done or not done at all. | Ch. 07 |

---

> **Usage tip**: on your first read-through, when you meet an abbreviation,
> guess the gist and keep going; after finishing a chapter, come back and
> check this table — the terms will be internalized quickly. Key terms are
> also annotated in place at their first appearance in each chapter.
