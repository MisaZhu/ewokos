SYS_DIR=../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
TARGET_DIR = $(BUILD_DIR)/rootfs

LDFLAGS = -L $(BUILD_DIR)/lib
CFLAGS += -I $(BUILD_DIR)/include

MTPFSD_OBJS = $(ARCH)/mtpfsd.o
MTPFSD = $(TARGET_DIR)/drivers/$(HW)/mtpfsd

$(MTPFSD): $(MTPFSD_OBJS) $(BUILD_DIR)/lib/libewoksys.a
	mkdir -p $(TARGET_DIR)/drivers/$(HW)
	$(LD) -Ttext=100 $(MTPFSD_OBJS) -o $(MTPFSD) $(LDFLAGS) $(EWOK_LIBC)

clean:
	rm -f $(MTPFSD) $(MTPFSD_OBJS)
