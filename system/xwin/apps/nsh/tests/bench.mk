# make -f tests/bench.mk ARCH=aarch64 HW=8gen3 bench
# Reuse production objects, with private copies of the three instrumented units.
include Makefile
BD = $(ARCH)/bench$(if $(filter count stages,$(BENCH_TRACE)),-$(BENCH_TRACE))
BO = $(filter-out $(ARCH)/bridge.o $(ARCH)/main.o $(ARCH)/widgets.o,$(OBJS)) $(BD)/widgets.o $(BD)/main.o $(BD)/bridge.o
.PHONY: bench
bench: $(BD)/nshbench

$(BD)/main.c $(BD)/bridge.c $(BD)/widgets.cpp: $(BD)/generated
$(BD)/generated: tests/bench.py tests/bench_trace.py tests/bench_stages.py tests/bench.js main.c bridge.c widgets.cpp res/base.js res/runtime.js res/desktop.js res/api.js
	mkdir -p $(BD)
	python3 tests/bench.py $(BD) $(if $(filter count,$(BENCH_TRACE)),--trace,$(if $(filter stages,$(BENCH_TRACE)),--stages))
	touch $@

$(BD)/widgets.o: $(BD)/widgets.cpp $(BD)/generated nsh.h
	$(CXX) $(CXXFLAGS) -I. -I$(BUILD_DIR)/include -Iqjs -c $< -o $@

$(BD)/%.o: $(BD)/%.c $(BD)/generated tests/bench.c nsh.h
	$(CC) $(CFLAGS) -I. -c $< -o $@

$(BD)/nshbench: $(BO) $(RUST_LIB) $(BUILD_DIR)/lib/libx.a $(BUILD_DIR)/lib/libwidget++.a
	$(LD) -Ttext=100 $(BO) $(RUST_LIB) -o $@ -L $(BUILD_DIR)/lib \
		-lavformat -lavcodec -lswscale -lswresample --whole-archive -lavutil --no-whole-archive $(EWOK_LIB_X) $(WEB_LIBS) $(EWOK_LIB_GRAPH) -lz -lwolfssl -lsocket -lopenlibm $(EWOK_LIBC) -lcxx $(shell $(CC) -print-libgcc-file-name)
