SYS_DIR=../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule
BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
CFLAGS += -I$(BUILD_DIR)/include
TASK = $(BUILD_DIR)/rootfs/apps/ewwayd/ewwayd
OBJS = $(ARCH)/server.o $(ARCH)/client.o $(ARCH)/input.o $(ARCH)/scene.o
OBJS += $(ARCH)/native.o $(ARCH)/popup.o $(ARCH)/selection.o $(ARCH)/shell.o $(ARCH)/apps.o
SESSION = $(BUILD_DIR)/rootfs/bin/wlsession
all: $(TASK) $(SESSION)

$(SESSION): $(ARCH)/wlsession.o $(addprefix $(BUILD_DIR)/lib/,libewoksys.a libgloss.a)
	$(LD) -Ttext=100 $(ARCH)/wlsession.o -o $@ -L$(BUILD_DIR)/lib $(EWOK_LIBC)

$(OBJS): wire.h server.h state.h native.h shell.h
$(ARCH)/client.o $(ARCH)/apps.o: apps.h
$(ARCH)/shell.o: ../xapps/Pinyin.inc

$(TASK): $(OBJS) $(addprefix $(BUILD_DIR)/lib/,libsocket.a libx.a libgraph.a libewoksys.a libgloss.a)
	$(LD) -Ttext=100 $(OBJS) -o $@ -L$(BUILD_DIR)/lib -lsocket $(EWOK_LIB_X) $(EWOK_LIB_GRAPH) $(EWOK_LIBC)

clean:
	rm -f $(OBJS) $(TASK) $(ARCH)/wlsession.o $(SESSION)
