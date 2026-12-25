SYS_DIR=../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule
.DEFAULT_GOAL := all
BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
BIN = $(BUILD_DIR)/rootfs/bin
CFLAGS += -I $(BUILD_DIR)/include
TOOLS = fd rg bat tldr
.PHONY: all clean
all: $(addprefix $(BIN)/,$(TOOLS))

$(BIN)/%: $(ARCH)/%.o $(BUILD_DIR)/lib/libewoksys.a $(BUILD_DIR)/lib/libc.a $(BUILD_DIR)/lib/libgloss.a
	$(LD) -Ttext=100 $< -o $@ -L $(BUILD_DIR)/lib $(EWOK_LIBC)

$(ARCH)/rg.o $(ARCH)/fd.o: search.c reader.h
	@mkdir -p $(ARCH)
	$(CC) $(CFLAGS) -DSEARCH_NAMES=$(if $(filter fd.o,$(@F)),1,0) -c $< -o $@

$(ARCH)/bat.o: reader.h

clean:
	rm -f $(addsuffix .o,$(addprefix $(ARCH)/,$(TOOLS)))
