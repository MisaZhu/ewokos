SYS_DIR=../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
TARGET_DIR = $(BUILD_DIR)/rootfs

LDFLAGS = -L $(BUILD_DIR)/lib

CFLAGS += -I $(BUILD_DIR)/include

VNCD_OBJS = $(ARCH)/vncd.o

VNCD = $(TARGET_DIR)/drivers/$(HW)/vncd

# -ldisplay before EWOK_LIB_GRAPH: vncd.o itself pulls no graph symbols, so
# display.o must load early for its graph refs to resolve against -lgraph.
$(VNCD): $(VNCD_OBJS) \
		$(BUILD_DIR)/lib/libewoksys.a \
		$(BUILD_DIR)/lib/libdisplay.a \
		$(BUILD_DIR)/lib/libgraph.a \
		$(BUILD_DIR)/lib/libsocket.a \
		$(BUILD_DIR)/lib/libz.a
	mkdir -p $(TARGET_DIR)/drivers/$(HW)
	$(LD) -Ttext=100 $(VNCD_OBJS) -o $(VNCD) $(LDFLAGS) -lsocket -ldisplay $(EWOK_LIB_GRAPH) $(EWOK_LIBC)

clean:
	rm -f $(VNCD_OBJS) $(VNCD)