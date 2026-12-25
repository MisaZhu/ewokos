SYS_DIR=../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
STARSHIP = $(BUILD_DIR)/rootfs/bin/starship
CFLAGS += -I $(BUILD_DIR)/include
OBJS = $(ARCH)/main.o $(ARCH)/prompt.o $(ARCH)/detect.o

$(STARSHIP): $(OBJS) $(BUILD_DIR)/lib/libewoksys.a
	$(LD) -Ttext=100 $(OBJS) -o $@ -L $(BUILD_DIR)/lib $(EWOK_LIBC)

$(ARCH)/main.o $(ARCH)/prompt.o: prompt.h
$(ARCH)/prompt.o $(ARCH)/detect.o: detect.h

clean:
	rm -f $(OBJS) $(OBJS:.o=.d) $(STARSHIP)
