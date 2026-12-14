#include <assert.h>
#include <limits.h>

#define main grep_main
#include "../grep.c"
#undef main

static void push_line(unsigned long lineno) {
    char text[32];
    size_t len = (size_t)snprintf(text, sizeof(text), "line %lu", lineno);
    ring_push(text, len, (off_t)lineno * 100, lineno);
    memset(text, 'X', sizeof(text));
}

static void expect_lines(unsigned long first, size_t count) {
    assert(g_ring_n == count);
    for (size_t i = 0; i < count; i++) {
        unsigned long lineno = first + i;
        const ctx_t *entry = ring_at(i);
        char expected[32];
        size_t len = (size_t)snprintf(expected, sizeof(expected), "line %lu", lineno);
        assert(entry->lineno == lineno);
        assert(entry->boff == (off_t)lineno * 100);
        assert(entry->len == len);
        assert(memcmp(entry->text, expected, len) == 0);
    }
}

static void exercise_ring(int limit) {
    o_before = limit;
    for (unsigned long i = 1; i <= 80; i++) {
        push_line(i);
        size_t count = i < (unsigned long)limit ? (size_t)i : (size_t)limit;
        expect_lines(i + 1 - count, count);
        assert(g_ring_cap <= (size_t)limit);
    }

    ring_clear();
    expect_lines(1, 0);
    push_line(1);
    expect_lines(1, 1);
    ring_clear();
    ring_clear();

    free(g_ring);
    g_ring = NULL;
    g_ring_cap = 0;
}

int main(void) {
    exercise_ring(1);
    exercise_ring(3);
    exercise_ring(19);
    exercise_ring(INT_MAX);
    puts("grep before-context unit tests passed");
    return 0;
}
