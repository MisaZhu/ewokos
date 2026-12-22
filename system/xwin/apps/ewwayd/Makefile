SYS_DIR=../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule
BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
CFLAGS += -I$(BUILD_DIR)/include
TASK = $(BUILD_DIR)/rootfs/apps/ewwayd/ewwayd
OBJS = $(ARCH)/server.o $(ARCH)/client.o
all: $(TASK)

$(OBJS): wire.h

$(TASK): $(OBJS) $(addprefix $(BUILD_DIR)/lib/,libsocket.a libx.a libgraph.a libewoksys.a libgloss.a)
	$(LD) -Ttext=100 $(OBJS) -o $@ -L$(BUILD_DIR)/lib -lsocket $(EWOK_LIB_X) $(EWOK_LIB_GRAPH) $(EWOK_LIBC)

clean:
	rm -f $(OBJS) $(TASK)
