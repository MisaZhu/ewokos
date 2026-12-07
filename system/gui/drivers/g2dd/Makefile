SYS_DIR=../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
TARGET_DIR = $(BUILD_DIR)/rootfs

LDFLAGS = -L $(BUILD_DIR)/lib

CFLAGS += -I $(BUILD_DIR)/include \
	-I $(SYS_DIR)/platform/$(ARCH)/include/$(ARCH)

# A2D alignment applies to surface pitch/base, not rectangle width. Route
# the complete QCOM8GEN3 crop to the BSP so the daemon never CPU-rasterizes tails.
ifeq ($(HW),8gen3)
CFLAGS += -DG2D_PITCH_ALIGN=4
# With no CPU tail the geometry helper first pulls g2d_arch.o from libbsp,
# after EWOK_LIB_GRAPH's libopenlibm was scanned. Resolve its math imports.
G2DD_LFLAGS = -lopenlibm
endif

G2DD_OBJS = $(ARCH)/g2dd.o

G2DD = $(TARGET_DIR)/drivers/$(HW)/g2dd

$(G2DD): $(G2DD_OBJS) \
		$(BUILD_DIR)/lib/libewoksys.a \
		$(BUILD_DIR)/lib/libgraph.a \
		$(BUILD_DIR)/lib/libbsp.a \
		$(BUILD_DIR)/lib/libdisplay.a \
		$(BUILD_DIR)/lib/libfont.a \
		$(BUILD_DIR)/lib/libdisplayman.a
	$(LD) -Ttext=100 $(G2DD_OBJS) -o $(G2DD) $(LDFLAGS) $(EWOK_LIB_GRAPH) $(G2DD_LFLAGS) $(EWOK_LIBC)

# The object dir is shared by every HW of this ARCH, while the staged bsp
# headers differ per machine (bsp_cl.h defines BSP_CL_DEFERRED only on
# deferred-submit back ends). A re-staged header must force a recompile,
# otherwise switching HW relinks a stale object against another machine's
# libbsp and hits undefined references (e.g. bsp_cl_finish on virt).
# Kept below the link rule so $(G2DD) stays the default goal.
$(ARCH)/g2dd.o: $(BUILD_DIR)/include/bsp/bsp_g2d.h \
		$(BUILD_DIR)/include/bsp/bsp_g3d.h \
		$(BUILD_DIR)/include/bsp/bsp_cl.h

clean:
	rm -f $(G2DD_OBJS)
