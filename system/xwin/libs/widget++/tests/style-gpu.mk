ARCH ?= aarch64
HW ?= 8gen3
BUILD_DIR ?= ../../../../build_$(ARCH)/$(HW)
include ../../../../platform/$(ARCH)/make.rule

style-gpu: style-gpu.cc $(BUILD_DIR)/lib/libwidget++.a
	$(CXX) $(CXXFLAGS) -I../include -I$(BUILD_DIR)/include -c $< -o $@.o
	$(LD) -Ttext=100 $@.o -o $@ -L$(BUILD_DIR)/lib --start-group $(EWOK_LIB_X) $(EWOK_LIB_GRAPH) $(EWOK_LIBC) -lcxx --end-group
