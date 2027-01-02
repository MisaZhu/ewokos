TASK = setup
TASK_OBJS = $(ARCH)/setup.o $(ARCH)/SetupUI.o $(ARCH)/SetupStore.o $(ARCH)/WifiPane.o $(ARCH)/EthernetPane.o $(ARCH)/BtPane.o $(ARCH)/ThemePane.o $(ARCH)/DisplayPane.o $(ARCH)/WmPane.o $(ARCH)/XtermPane.o $(ARCH)/XPane.o $(ARCH)/XlauncherPane.o

SYS_DIR=../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
TARGET_ROOT_DIR = $(BUILD_DIR)/rootfs

LDFLAGS = -L $(BUILD_DIR)/lib
CXXFLAGS += -I $(BUILD_DIR)/include

APP_DIR = $(TARGET_ROOT_DIR)/apps/$(TASK)

all: $(TASK)

$(TASK): $(TASK_OBJS) \
		$(BUILD_DIR)/lib/libewoksys.a  \
		$(BUILD_DIR)/lib/libewokstl.a \
		$(BUILD_DIR)/lib/libx++.a \
		$(BUILD_DIR)/lib/libx.a \
		$(BUILD_DIR)/lib/libfont.a \
		$(BUILD_DIR)/lib/libgraph.a \
		$(BUILD_DIR)/lib/libwidget++.a \
		$(BUILD_DIR)/lib/libcxx.a
	mkdir -p $(APP_DIR)
	$(LD) -Ttext=100 $(TASK_OBJS) -o $(APP_DIR)/$(TASK) $(LDFLAGS) $(EWOK_LIB_X) $(EWOK_LIB_GRAPH) $(EWOK_LIBC) -lcxx
	if [ -d res ]; then cp -r res $(APP_DIR); fi

# header deps must stay BELOW the link rule (first target wins default goal)
$(ARCH)/setup.o: SetupUI.h WifiPane.h EthernetPane.h BtPane.h ThemePane.h DisplayPane.h WmPane.h XtermPane.h XPane.h XlauncherPane.h
$(ARCH)/SetupUI.o: SetupUI.h
$(ARCH)/SetupStore.o: SetupStore.h
$(ARCH)/WifiPane.o: WifiPane.h SetupUI.h
$(ARCH)/EthernetPane.o: EthernetPane.h SetupUI.h
$(ARCH)/BtPane.o: BtPane.h SetupUI.h
$(ARCH)/ThemePane.o: ThemePane.h SetupUI.h SetupStore.h
$(ARCH)/DisplayPane.o: DisplayPane.h SetupUI.h
$(ARCH)/WmPane.o: WmPane.h SetupUI.h SetupStore.h
$(ARCH)/XtermPane.o: XtermPane.h SetupUI.h SetupStore.h
$(ARCH)/XPane.o: XPane.h SetupUI.h
$(ARCH)/XlauncherPane.o: XlauncherPane.h SetupUI.h SetupStore.h

clean:
	rm -f $(TASK_OBJS)
	rm -fr $(APP_DIR)