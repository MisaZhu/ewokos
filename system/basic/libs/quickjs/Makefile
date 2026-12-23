SYS_DIR = ../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
LIB = $(BUILD_DIR)/lib/libquickjs.a
HEADER = $(BUILD_DIR)/include/quickjs.h
OBJS = $(addprefix $(ARCH)/,quickjs.o libregexp.o libunicode.o dtoa.o)

CFLAGS += -std=gnu11 -I$(BUILD_DIR)/include -Dalloca=__builtin_alloca \
	-DNDEBUG -fno-strict-aliasing -Wno-sign-compare -Werror=implicit-function-declaration \
	-include pthread.h -include time.h

.PHONY: all clean
all: $(LIB) $(HEADER)

$(LIB): $(OBJS)
	@mkdir -p $(dir $@)
	$(AR) rcs $@ $^

$(OBJS): Makefile

$(HEADER): quickjs.h
	@mkdir -p $(dir $@)
	cp $< $@

clean:
	rm -f $(OBJS) $(OBJS:.o=.d) $(LIB) $(HEADER)
