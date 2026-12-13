#include <stdlib.h>

long long llabs(long long j) {
	/* -(LLONG_MIN) is signed-overflow UB; use unsigned two's-complement. */
	return j < 0 ? (long long)(0ull - (unsigned long long)j) : j;
}
