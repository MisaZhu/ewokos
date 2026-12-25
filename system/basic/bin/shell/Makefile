SYS_DIR=../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
TARGET_DIR = $(BUILD_DIR)/rootfs

LDFLAGS = -L $(BUILD_DIR)/lib

CFLAGS += -I $(BUILD_DIR)/include -I./ -I $(SYS_DIR)/network/libs/utils/include

SHELL_OBJS = $(ARCH)/shell.o $(ARCH)/gets.o $(ARCH)/cmd.o $(ARCH)/prompt.o $(ARCH)/detect.o

SHELL_PROC = $(TARGET_DIR)/bin/shell

$(SHELL_PROC): $(SHELL_OBJS) \
		$(BUILD_DIR)/lib/libewoksys.a 
	$(LD) -Ttext=100 $(SHELL_OBJS) -o $(SHELL_PROC) $(LDFLAGS) $(EWOK_LIBC)

clean:
	rm -f $(SHELL_OBJS) $(SHELL_OBJS:.o=.d)

$(ARCH)/gets.o: ../fuzzy/picker.h
$(ARCH)/cmd.o: navigation.h ../fuzzy/picker.h

# Link the same sources as /bin/starship without sharing writable build
# products with a parallel build of the CLI.
$(ARCH)/shell.o: ../starship/prompt.h
$(ARCH)/prompt.o $(ARCH)/detect.o: $(ARCH)/%.o: ../starship/%.c ../starship/detect.h ../starship/prompt.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@
