# From the repository root after building the Gaokun3 user SDK:
# make -f system/xwin/apps/ewwayd/tests/wlverify.mk
ARCH = aarch64
BSP_LFLAGS = -lbsp -ladreno
SDK ?= system/build_aarch64/8gen3
include system/platform/aarch64/make.rule

.PHONY: wlverify
wlverify:
	$(CC) $(CFLAGS) -O2 -I$(SDK)/include -c system/xwin/apps/ewwayd/tests/wlverify.c -o $(SDK)/wlverify.o
	$(LD) -Ttext=100 $(SDK)/wlverify.o -o $(SDK)/rootfs/bin/wlverify -L$(SDK)/lib $(EWOK_LIB_X) $(EWOK_LIB_GRAPH) $(EWOK_LIBC)

.PHONY: check-wlverify
check-wlverify:
	cc -std=c99 -Wall -Wextra -Werror system/xwin/apps/ewwayd/tests/wlverify_test.c -o $(SDK)/wlverify_test
	$(SDK)/wlverify_test
