#ifndef EWOKOS_TRACE_RING_H
#define EWOKOS_TRACE_RING_H

#include <stdint.h>
#include <stddef.h>
#include <trace_abi.h>

/*
 * Kernel-side layout of the trace ring.  The ring is a page-aligned buffer:
 * a small header followed by fixed-size records.  Each record is published
 * independently with a sequence number so a reader can validate the record
 * it just copied even while other slots are being overwritten (the v2
 * layout used by the reference implementation).
 */
#define TRACE_RING_MAGIC        0x54524345U
#define TRACE_RING_VERSION      2U
#define TRACE_RING_DATA_OFFSET  4096U
#define TRACE_TEXT_MAX          (TRACE_RECORD_SIZE - sizeof(uint64_t) - sizeof(uint32_t))
#define TRACE_RING_MASK_ALL     (TRACE_MASK_USER | TRACE_MASK_SCHED)
#define TRACE_SESSION_START     "# trace_session_start\n"

typedef struct trace_record {
	uint64_t sequence;
	uint32_t length;
	uint8_t text[TRACE_TEXT_MAX];
} trace_record_s;

typedef struct trace_ring {
	uint32_t magic, version;
	uint64_t capacity;
	uint64_t reserved, written, dropped_records;
	uint64_t persisted;
	uint32_t enabled_mask;
} trace_ring_s;

/*
 * Ring accesses are serialized by the kernel trace lock, so these helpers
 * only need to keep the compiler from reordering the record publication and
 * reader validation.  Plain volatile accesses + __sync_synchronize() also
 * avoid libatomic calls for 64-bit objects on 32-bit targets (ARM/RISC-V/x86
 * kernels link no libatomic).
 */
static inline uint32_t trace_atomic_u32_load_acquire(const volatile uint32_t* p) {
	__sync_synchronize();
	return *p;
}
static inline uint32_t trace_atomic_u32_load_relaxed(const volatile uint32_t* p) {
	return *p;
}
static inline void trace_atomic_u32_store_release(volatile uint32_t* p, uint32_t v) {
	*p = v;
	__sync_synchronize();
}
static inline uint64_t trace_atomic_u64_load_acquire(const volatile uint64_t* p) {
	__sync_synchronize();
	return *p;
}
static inline uint64_t trace_atomic_u64_load_relaxed(const volatile uint64_t* p) {
	return *p;
}
static inline void trace_atomic_u64_store_release(volatile uint64_t* p, uint64_t v) {
	*p = v;
	__sync_synchronize();
}
static inline void trace_atomic_u64_store_relaxed(volatile uint64_t* p, uint64_t v) {
	*p = v;
}
static inline void trace_atomic_u32_store_relaxed(volatile uint32_t* p, uint32_t v) {
	*p = v;
}
static inline void trace_atomic_fence_seq_cst(void) {
	__sync_synchronize();
}
static inline uint8_t trace_atomic_u8_load_relaxed(const volatile uint8_t* p) {
	return *p;
}
static inline void trace_atomic_u8_store_relaxed(volatile uint8_t* p, uint8_t v) {
	*p = v;
}

static inline void trace_ring_init(trace_ring_s* ring, uint64_t size, uint32_t mask) {
	trace_atomic_u32_store_release(&ring->magic, 0U);
	ring->version = TRACE_RING_VERSION;
	ring->capacity = size > TRACE_RING_DATA_OFFSET ?
		(size - TRACE_RING_DATA_OFFSET) / sizeof(trace_record_s) : 0;
	ring->reserved = ring->written = ring->dropped_records = ring->persisted = 0;
	ring->enabled_mask = mask & TRACE_RING_MASK_ALL;
	trace_atomic_u32_store_release(&ring->magic, TRACE_RING_MAGIC);
}

/* Append one newline-terminated record.  Callers must serialize writers. */
static inline int trace_ring_append(trace_ring_s* ring, const char* text, uint32_t length) {
	if (ring == NULL || !ring->capacity || !length ||
	    length > TRACE_TEXT_MAX || text == NULL || text[length - 1] != '\n')
		return 0;
	trace_record_s* records = (trace_record_s*)((uint8_t*)ring + TRACE_RING_DATA_OFFSET);
	uint64_t index = trace_atomic_u64_load_relaxed(&ring->written);
	trace_record_s* record = &records[index % ring->capacity];
	uint64_t sequence = (index + 1ULL) << 1;
	trace_atomic_u64_store_relaxed(&record->sequence, sequence | 1ULL);
	trace_atomic_fence_seq_cst();
	for (uint32_t i = 0; i < length; i++)
		trace_atomic_u8_store_relaxed(&record->text[i], (uint8_t)text[i]);
	trace_atomic_u32_store_relaxed(&record->length, length);
	trace_atomic_u64_store_release(&record->sequence, sequence);
	trace_atomic_u64_store_release(&ring->written, index + 1);
	return 1;
}

/*
 * Copy whole records starting at *cursor until limit bytes are filled.
 * Records overwritten before *cursor are skipped and reported in *lost.
 * A session-start marker encountered after some output ends the batch so
 * the consumer can see the boundary.  *cursor advances to the next record
 * to acknowledge; it is also updated when no record fit (so a caller can
 * skip an overwritten prefix without copying data).
 */
static inline uint64_t trace_ring_copy(trace_ring_s* ring, uint64_t* cursor,
	char* out, uint64_t limit, uint64_t* lost) {
	if (lost != NULL) *lost = 0;
	if (ring == NULL || cursor == NULL || out == NULL || lost == NULL || limit == 0)
		return 0;
	if (trace_atomic_u32_load_acquire(&ring->magic) != TRACE_RING_MAGIC ||
	    ring->version != TRACE_RING_VERSION || !ring->capacity)
		return 0;
	trace_record_s* records = (trace_record_s*)((uint8_t*)ring + TRACE_RING_DATA_OFFSET);
	for (uint32_t retry = 0; retry < 8U; retry++) {
		uint64_t end = trace_atomic_u64_load_acquire(&ring->written);
		uint64_t before = *cursor > end ? end : *cursor;
		uint64_t oldest = end > ring->capacity ? end - ring->capacity : 0;
		uint64_t from = before < oldest ? oldest : before;
		uint64_t skipped = from - before;
		uint64_t next = from, bytes = 0;
		uint32_t changed = 0;
		while (next < end) {
			trace_record_s* record = &records[next % ring->capacity];
			uint64_t sequence = (next + 1ULL) << 1;
			if (trace_atomic_u64_load_acquire(&record->sequence) != sequence) {
				changed = 1;
				break;
			}
			uint32_t length = trace_atomic_u32_load_relaxed(&record->length);
			if (!length || length > TRACE_TEXT_MAX || length > limit - bytes)
				break;
			for (uint32_t i = 0; i < length; i++)
				out[bytes + i] = (char)trace_atomic_u8_load_relaxed(&record->text[i]);
			trace_atomic_fence_seq_cst();
			if (trace_atomic_u64_load_acquire(&record->sequence) != sequence) {
				changed = 1;
				break;
			}
			if (bytes && length == sizeof("# trace_session_start\n") - 1U) {
				static const char start[] = "# trace_session_start\n";
				uint32_t i = 0;
				while (i < length && out[bytes + i] == start[i]) i++;
				if (i == length)
					break; /* leave the marker for the next batch */
			}
			bytes += length;
			next++;
		}
		if (!bytes) {
			if (changed) continue;
			*lost = skipped;
			*cursor = next;
			return 0;
		}
		*lost = skipped;
		*cursor = next;
		return bytes;
	}
	return 0;
}

#endif /* EWOKOS_TRACE_RING_H */
