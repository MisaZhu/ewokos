/* Run with sh system/basic/libs/quickjs/tests/run-host.sh */
#include <assert.h>
#include <string.h>
#include "quickjs.h"

static JSValue eval(JSContext *ctx, const char *code)
{
    JSValue value = JS_Eval(ctx, code, strlen(code), "host.js", JS_EVAL_TYPE_GLOBAL);
    assert(!JS_IsException(value));
    return value;
}

static void test_rows(JSContext *ctx)
{
    JSValue row = eval(ctx, "[1, -0.5, 3]");
    JSValue same = eval(ctx, "[1, -0.5, 3]");
    JSValue other = eval(ctx, "[1, -1, 3]");
    double out[3];
    assert(JS_CopyNumberArray(ctx, row, 3, out));
    assert(out[0] == 1 && out[1] == -0.5 && out[2] == 3);
    assert(JS_CompareNumberArray(ctx, row, same, 3) == 1);
    assert(JS_CompareNumberArray(ctx, row, other, 3) == 0);

    const char *fallback[] = {
        "[1, -0.5]",
        "[1, -0.5, 3,,]", /* Dense prefix matches, logical length differs. */
        "[1, -0.5, '3']",
        "new Proxy([1, -0.5, 3], { get() { throw Error('trap') } })",
    };
    for (size_t i = 0; i < sizeof(fallback) / sizeof(fallback[0]); ++i) {
        JSValue value = eval(ctx, fallback[i]);
        assert(!JS_CopyNumberArray(ctx, value, 3, out));
        assert(JS_CompareNumberArray(ctx, row, value, 3) == -1);
        assert(!JS_HasException(ctx));
        JS_FreeValue(ctx, value);
    }
    JS_FreeValue(ctx, other);
    JS_FreeValue(ctx, same);
    JS_FreeValue(ctx, row);
}

static void test_heap(JSRuntime *rt)
{
    const size_t bytes = 1200000;
    JS_SetMemoryLimit(rt, 2000000);
    void *p = js_malloc_rt(rt, bytes);
    assert(p && js_malloc_usable_size_rt(rt, p) >= bytes);
    assert(!js_malloc_rt(rt, bytes));
    js_free_rt(rt, p);
    /* Freeing the first allocation must restore the budget. */
    p = js_malloc_rt(rt, bytes);
    assert(p);
    js_free_rt(rt, p);
}

int main(void)
{
    JSRuntime *rt = JS_NewRuntime();
    assert(rt);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx);
    test_rows(ctx);
    JS_FreeContext(ctx);
    test_heap(rt);
    JS_FreeRuntime(rt);
    return 0;
}
