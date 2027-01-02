# Host-side kernel unit tests.  Run with: make -C kernel/tests run
CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra
TRACE_INC = ../kernel/include

test_trace_ring: test_trace_ring.c $(TRACE_INC)/trace_ring.h $(TRACE_INC)/trace_abi.h
	$(CC) $(CFLAGS) -std=c11 -I$(TRACE_INC) test_trace_ring.c -o $@

run: test_trace_ring
	./test_trace_ring

clean:
	rm -f test_trace_ring

.PHONY: run clean
