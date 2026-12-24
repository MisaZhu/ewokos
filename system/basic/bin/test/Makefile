SYS_DIR=../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
TARGET_DIR = $(BUILD_DIR)/rootfs

LDFLAGS = -L $(BUILD_DIR)/lib
CFLAGS += -I $(BUILD_DIR)/include

TEST_OBJS = $(ARCH)/test.o
DMATEST_OBJS = $(ARCH)/dmatest.o
SHMCTEST_OBJS = $(ARCH)/shmctest.o
KLOCKSTAT_OBJS = $(ARCH)/klockstat.o

TEST = $(TARGET_DIR)/bin/test
DMATEST = $(TARGET_DIR)/bin/dmatest
SHMCTEST = $(TARGET_DIR)/bin/shmctest
KLOCKSTAT = $(TARGET_DIR)/bin/klockstat
IPCSTAT = $(TARGET_DIR)/bin/ipcstat

.DEFAULT_GOAL := all
all: $(IPCSTAT) $(TEST) $(DMATEST) $(SHMCTEST) $(KLOCKSTAT)

$(IPCSTAT): $(ARCH)/ipcstat.o $(BUILD_DIR)/lib/libewoksys.a
	$(LD) -Ttext=100 $< -o $@ $(LDFLAGS) $(EWOK_LIBC)

$(TEST): $(TEST_OBJS) \
		$(BUILD_DIR)/lib/libewoksys.a
		$(LD) -Ttext=100 $(TEST_OBJS) -o $(TEST) $(LDFLAGS) $(EWOK_LIBC) 

$(DMATEST): $(DMATEST_OBJS) \
		$(BUILD_DIR)/lib/libewoksys.a
		$(LD) -Ttext=100 $(DMATEST_OBJS) -o $(DMATEST) $(LDFLAGS) $(EWOK_LIBC)

$(SHMCTEST): $(SHMCTEST_OBJS) \
		$(BUILD_DIR)/lib/libewoksys.a
		$(LD) -Ttext=100 $(SHMCTEST_OBJS) -o $(SHMCTEST) $(LDFLAGS) $(EWOK_LIBC)

$(KLOCKSTAT): $(KLOCKSTAT_OBJS) \
		$(BUILD_DIR)/lib/libewoksys.a
		$(LD) -Ttext=100 $(KLOCKSTAT_OBJS) -o $(KLOCKSTAT) $(LDFLAGS) $(EWOK_LIBC)

clean:
	rm -f $(ARCH)/ipcstat.o $(TEST_OBJS) $(DMATEST_OBJS) $(SHMCTEST_OBJS) $(KLOCKSTAT_OBJS)
