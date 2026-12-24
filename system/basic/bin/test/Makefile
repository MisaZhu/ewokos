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

ROUTER_TESTS = regiontest fastbench ipcstress posixtest routecheck ipcstat ipcbench corecontract msgcontract memcontract
ROUTER_BINS = $(addprefix $(TARGET_DIR)/bin/,$(ROUTER_TESTS))

.DEFAULT_GOAL := all
all: $(ROUTER_BINS) $(TEST) $(DMATEST) $(SHMCTEST) $(TARGET_DIR)/bin/msgtest $(TARGET_DIR)/bin/buftest $(TARGET_DIR)/bin/lendtest $(TARGET_DIR)/bin/movetest $(KLOCKSTAT)

$(TEST): $(TEST_OBJS) \
		$(BUILD_DIR)/lib/libewoksys.a
		$(LD) -Ttext=100 $(TEST_OBJS) -o $(TEST) $(LDFLAGS) $(EWOK_LIBC) 

$(DMATEST): $(DMATEST_OBJS) \
		$(BUILD_DIR)/lib/libewoksys.a
		$(LD) -Ttext=100 $(DMATEST_OBJS) -o $(DMATEST) $(LDFLAGS) $(EWOK_LIBC)

$(SHMCTEST): $(SHMCTEST_OBJS) \
		$(BUILD_DIR)/lib/libewoksys.a
		$(LD) -Ttext=100 $(SHMCTEST_OBJS) -o $(SHMCTEST) $(LDFLAGS) $(EWOK_LIBC)

$(TARGET_DIR)/bin/msgtest: $(ARCH)/msgtest.o $(BUILD_DIR)/lib/libewoksys.a
	$(LD) -Ttext=100 $< -o $@ $(LDFLAGS) $(EWOK_LIBC)

$(TARGET_DIR)/bin/buftest: $(ARCH)/buftest.o $(BUILD_DIR)/lib/libewoksys.a
	$(LD) -Ttext=100 $< -o $@ $(LDFLAGS) $(EWOK_LIBC)

$(TARGET_DIR)/bin/lendtest: $(ARCH)/lendtest.o $(BUILD_DIR)/lib/libewoksys.a
	$(LD) -Ttext=100 $< -o $@ $(LDFLAGS) $(EWOK_LIBC)

$(TARGET_DIR)/bin/movetest: $(ARCH)/movetest.o $(BUILD_DIR)/lib/libewoksys.a
	$(LD) -Ttext=100 $< -o $@ $(LDFLAGS) $(EWOK_LIBC)

$(ROUTER_BINS): $(TARGET_DIR)/bin/%: $(ARCH)/%.o $(BUILD_DIR)/lib/libewoksys.a
	$(LD) -Ttext=100 $< -o $@ $(LDFLAGS) $(EWOK_LIBC)

# Opt-in AArch64 diagnostics. Keep both variants outside the default rootfs.
ifeq ($(ARCH),aarch64)
.PHONY: tailprobe
tailprobe: $(ARCH)/tailprobe $(ARCH)/tailprobe-ns

$(ARCH)/tailprobe-ns.o: tailprobe.c
	$(CC) $(CFLAGS) -DNO_TRACE -c $< -o $@

$(ARCH)/tailprobe $(ARCH)/tailprobe-ns: $(ARCH)/%: $(ARCH)/%.o $(BUILD_DIR)/lib/libewoksys.a
	$(LD) -Ttext=100 $< -o $@ $(LDFLAGS) $(EWOK_LIBC)
endif

$(KLOCKSTAT): $(KLOCKSTAT_OBJS) \
		$(BUILD_DIR)/lib/libewoksys.a
		$(LD) -Ttext=100 $(KLOCKSTAT_OBJS) -o $(KLOCKSTAT) $(LDFLAGS) $(EWOK_LIBC)

clean:
	rm -f $(ARCH)/tailprobe $(ARCH)/tailprobe-ns $(ARCH)/tailprobe.o $(ARCH)/tailprobe-ns.o
	rm -f $(addprefix $(ARCH)/,$(addsuffix .o,$(ROUTER_TESTS)))
	rm -f $(ARCH)/movetest.o $(ARCH)/lendtest.o $(ARCH)/buftest.o $(ARCH)/msgtest.o $(TEST_OBJS) $(DMATEST_OBJS) $(SHMCTEST_OBJS) $(KLOCKSTAT_OBJS)
