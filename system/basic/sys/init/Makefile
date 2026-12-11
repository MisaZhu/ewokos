SYS_DIR=../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
TARGET_DIR = $(BUILD_DIR)/rootfs

LDFLAGS = -L $(BUILD_DIR)/lib

CFLAGS += -I $(BUILD_DIR)/include

INIT_OBJS = $(ARCH)/init.o $(ARCH)/readfs.o $(ARCH)/cap_policy.o
	
INIT = $(TARGET_DIR)/sbin/init

$(INIT): $(INIT_OBJS) \
		$(BUILD_DIR)/lib/libewoksys.a  \
		$(BUILD_DIR)/lib/libbsp.a \
		$(BUILD_DIR)/lib/libsd.a \
		$(BUILD_DIR)/lib/libtinyjson.a \
		$(BUILD_DIR)/lib/libext3.a 
	$(LD) -Ttext=100 $(INIT_OBJS) -o $(INIT) $(LDFLAGS)  $(BSP_LFLAGS) -lsd -lext3 -lext2 -ltinyjson  $(EWOK_LIBC) 

clean:
	rm -fr $(INIT) $(INIT_OBJS)
