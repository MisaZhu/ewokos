SYS_DIR=../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
TARGET_DIR = $(BUILD_DIR)

LDFLAGS = -L $(TARGET_DIR)/lib

CFLAGS += -Iinclude -I $(TARGET_DIR)/include

LIB_font_OBJS = $(ARCH)/src/font.o $(ARCH)/src/font_cs.o

LIB_font = $(TARGET_DIR)/lib/libfont.a

$(LIB_font): $(LIB_font_OBJS) include/font/wl_fonts.h
	$(AR) rcs $(LIB_font) $(LIB_font_OBJS)
	cp -r include/* $(TARGET_DIR)/include


clean:
	rm -f $(LIB_font_OBJS)
	rm -f $(LIB_font)

