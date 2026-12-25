SYS_DIR = ../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
TARGET_DIR = $(BUILD_DIR)/rootfs
TMUX = $(TARGET_DIR)/bin/tmux
FOOT = $(SYS_DIR)/xwin/apps/foot
LICENSE = $(TARGET_DIR)/usr/share/licenses/tmux/foot-LICENSE
OBJS = $(ARCH)/main.o $(ARCH)/mux.o $(ARCH)/pane_pty.o

CFLAGS += -I$(BUILD_DIR)/include
CXXFLAGS += -I$(BUILD_DIR)/include

.PHONY: all clean
all: $(TMUX) $(LICENSE)

$(TMUX): $(OBJS) $(BUILD_DIR)/lib/libewoksys.a $(BUILD_DIR)/lib/libewokstl.a
	$(LD) -Ttext=100 $(OBJS) -o $@ -L$(BUILD_DIR)/lib -lewokstl $(EWOK_LIBC)

$(ARCH)/main.o: mux.h
$(ARCH)/mux.o: mux.h pane_pty.h $(FOOT)/FootGrid.h $(FOOT)/vt.inc \
	$(SYS_DIR)/xwin/libs/widget++/include/Widget/TerminalGrid.h
$(ARCH)/pane_pty.o: pane_pty.h $(SYS_DIR)/xwin/apps/nsh/daily-pty-slave.inc

$(LICENSE): $(FOOT)/LICENSE
	mkdir -p $(dir $@)
	cp $< $@

clean:
	rm -f $(OBJS) $(OBJS:.o=.d) $(TMUX) $(LICENSE)
