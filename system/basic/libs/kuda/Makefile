SYS_DIR=../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
TARGET_DIR = $(BUILD_DIR)

# -Iinclude/-Isrc ahead of the staged tree: the lib compiles against its own
# current headers, not a stale staged copy.
CFLAGS += -Iinclude -Isrc -I $(TARGET_DIR)/include

OBJS = $(patsubst src/%.c,$(ARCH)/src/%.o,$(wildcard src/*.c))

LIB = $(TARGET_DIR)/lib/libkuda.a

all: $(LIB)

$(LIB): $(OBJS)
	mkdir -p $(TARGET_DIR)/lib $(TARGET_DIR)/include
	rm -f $(LIB)
	$(AR) rcs $(LIB) $(OBJS)
	cp include/kuda.h include/kuda_sim.h $(TARGET_DIR)/include/

$(ARCH)/src/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -rf $(ARCH)
	rm -f $(LIB)

.PHONY: all clean