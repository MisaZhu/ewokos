CFLAGS += -Iqjs
QJS_OBJS = $(addprefix $(ARCH)/qjs/,quickjs.o cutils.o dtoa.o libregexp.o libunicode.o)

$(QJS_OBJS): $(ARCH)/qjs/%.o: qjs/%.c qjs/quickjs.mk
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -std=gnu11 -Dalloca=__builtin_alloca -fno-strict-aliasing -DNDEBUG -Wno-sign-compare -Werror=implicit-function-declaration -c $< -o $@
