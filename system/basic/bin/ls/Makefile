SYS_DIR=../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
TARGET_DIR = $(BUILD_DIR)/rootfs

LDFLAGS = -L $(BUILD_DIR)/lib

CFLAGS += -I $(BUILD_DIR)/include

LS_OBJS = $(ARCH)/ls.o

LS = $(TARGET_DIR)/bin/ls

.DEFAULT_GOAL := all
ALIASES = $(addprefix $(TARGET_DIR)/bin/,eza lt lsa lta)
.PHONY: all clean
all: $(LS) $(ALIASES)
$(ALIASES): $(LS)
	cp $< $@

$(LS): $(LS_OBJS) \
		$(BUILD_DIR)/lib/libewoksys.a 
	$(LD) -Ttext=100 $(LS_OBJS) -o $(LS) $(LDFLAGS) $(EWOK_LIBC)

clean:
	rm -f $(LS_OBJS)

