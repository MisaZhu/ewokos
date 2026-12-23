SYS_DIR=../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule
BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
CFLAGS += -I$(BUILD_DIR)/include
TASK = $(BUILD_DIR)/rootfs/apps/online/online
# Reuse the installed FFmpeg port only. Do not build NSH or fetch projects.
AV = $(addprefix $(BUILD_DIR)/lib/,libavformat.a libavcodec.a libavutil.a libswresample.a libswscale.a)
VIDEO ?= $(if $(filter yes,$(NSH)),yes,$(if $(filter-out $(wildcard $(AV)),$(AV)),no,yes))
OBJ = $(ARCH)/$(HW)/video-$(VIDEO)
OBJS = $(addprefix $(OBJ)/,main.o browser.o network.o media.o)
ifeq ($(VIDEO),yes)
CFLAGS += -DONLINE_VIDEO
OBJS += $(OBJ)/video.o
VIDEO_LIBS = -lavformat -lavcodec -lswscale -lswresample --whole-archive -lavutil --no-whole-archive -lwolfssl
$(OBJ)/video.o: ../nsh/video.c ../nsh/nsh.h $(AV)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@
endif
.DEFAULT_GOAL := all
.PHONY: all clean
all: $(TASK)
ifeq ($(VIDEO),yes)
all: $(dir $(TASK))LICENSE-FFMPEG
$(dir $(TASK))LICENSE-FFMPEG: ../nsh/res/LICENSE-FFMPEG
	@mkdir -p $(dir $@)
	cp $< $@
endif
$(OBJ)/%.o: %.c online.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@
.PHONY: relink
$(TASK): relink $(OBJS) $(addprefix $(BUILD_DIR)/lib/,libewwl.a libsocket.a libewoksys.a libgloss.a)
	$(LD) -Ttext=100 $(OBJS) -o $@ -L$(BUILD_DIR)/lib --start-group -lewwl $(VIDEO_LIBS) -lsocket -ltinyjson $(EWOK_LIB_GRAPH) $(EWOK_LIBC) --end-group $(shell $(CC) -print-libgcc-file-name)
clean:
	rm -f $(OBJS) $(TASK)
