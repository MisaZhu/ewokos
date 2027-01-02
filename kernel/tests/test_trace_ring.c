/*
 * Host-side unit test for the trace ring layout/reader.
 *
 *   make -C kernel/tests run
 *
 * It exercises whole-record reads, partial-buffer behavior, ring overwrite
 * gaps, sequence validation, bad ring versions and session boundaries.
 */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <trace_ring.h>

static uint8_t memory[TRACE_RING_DATA_OFFSET + 3U * TRACE_RECORD_SIZE] __attribute__((aligned(4096)));
static int failures;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while (0)

int main(void) {
	trace_ring_s *ring = (trace_ring_s *)memory;
	char out[2048], maximum[TRACE_TEXT_MAX];
	uint64_t cursor = 0, lost = 99, other = 0;

	trace_ring_init(ring, sizeof(memory), TRACE_MASK_ALL);
	CHECK(ring->capacity == 3 && ring->enabled_mask == TRACE_MASK_ALL);
	CHECK(sizeof(trace_record_s) == TRACE_RECORD_SIZE);
	CHECK(trace_ring_copy(ring, &cursor, out, sizeof(out), &lost) == 0 && lost == 0);
	CHECK(!trace_ring_append(ring, "invalid", 7));
	CHECK(!trace_ring_append(ring, "", 0));
	CHECK(trace_ring_append(ring, "first\n", 6));
	CHECK(trace_ring_copy(ring, &cursor, out, 5, &lost) == 0 && cursor == 0);
	CHECK(trace_ring_append(ring, "second\n", 7));
	CHECK(trace_ring_copy(ring, &cursor, out, 10, &lost) == 6 && cursor == 1);
	CHECK(memcmp(out, "first\n", 6) == 0 && !lost);
	CHECK(trace_ring_copy(ring, &cursor, out, 10, &lost) == 7 && cursor == 2);
	CHECK(trace_ring_copy(ring, &other, out, sizeof(out), &lost) == 13 && other == 2);
	CHECK(trace_ring_append(ring, "third\n", 6));
	CHECK(trace_ring_append(ring, "fourth\n", 7));
	CHECK(trace_ring_append(ring, "fifth\n", 6));
	cursor = 0;
	CHECK(trace_ring_copy(ring, &cursor, out, sizeof(out), &lost) == 19);
	CHECK(cursor == 5 && lost == 2 && !memcmp(out, "third\nfourth\nfifth\n", 19));

	memset(maximum, 'x', sizeof(maximum));
	maximum[sizeof(maximum) - 1] = '\n';
	CHECK(trace_ring_append(ring, maximum, sizeof(maximum)));
	CHECK(!trace_ring_append(ring, maximum, sizeof(maximum) + 1U));
	cursor = 5;
	CHECK(trace_ring_copy(ring, &cursor, out, sizeof(out), &lost) == sizeof(maximum));
	CHECK(cursor == 6);

	/* The record in slot 2 is now being written (odd sequence): the reader
	 * must retry and see no progress rather than return torn text. */
	trace_record_s *records = (trace_record_s *)(memory + TRACE_RING_DATA_OFFSET);
	uint64_t sequence = records[2].sequence;
	records[2].sequence = sequence | 1ULL;
	CHECK(!trace_ring_copy(ring, &cursor, out, sizeof(out), &lost) && cursor == 6);
	records[2].sequence = sequence;

	ring->version++;
	CHECK(!trace_ring_copy(ring, &cursor, out, sizeof(out), &lost));
	ring->version--;

	trace_ring_init(ring, sizeof(memory), 0);
	cursor = 0;
	CHECK(trace_ring_append(ring, "old\n", 4));
	CHECK(trace_ring_append(ring, TRACE_SESSION_START, sizeof(TRACE_SESSION_START) - 1U));
	CHECK(trace_ring_append(ring, "new\n", 4));
	CHECK(trace_ring_copy(ring, &cursor, out, sizeof(out), &lost) == 4 && cursor == 1);
	CHECK(!memcmp(out, "old\n", 4));
	CHECK(trace_ring_copy(ring, &cursor, out, sizeof(out), &lost) == sizeof(TRACE_SESSION_START) + 3U && cursor == 3);
	CHECK(!memcmp(out, TRACE_SESSION_START "new\n", sizeof(TRACE_SESSION_START) + 3U));

	/* Zero-byte buffer / ring without capacity: no crash, no progress. */
	trace_ring_init(ring, sizeof(memory), 0);
	CHECK(trace_ring_append(ring, "one\n", 4));
	cursor = 0;
	CHECK(trace_ring_copy(ring, &cursor, out, 0, &lost) == 0 && cursor == 0 && lost == 0);
	trace_ring_init(ring, TRACE_RING_DATA_OFFSET, 0);
	CHECK(!trace_ring_append(ring, "x\n", 2));
	CHECK(!trace_ring_copy(ring, &cursor, out, sizeof(out), &lost));

	printf("trace ring test: %s\n", failures ? "FAILED" : "passed");
	return failures != 0;
}
