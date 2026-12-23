all: x_libs
	@echo "all done."

DIRS = x x++ widget++
ifeq ($(WAYLAND),yes)
DIRS += ewwl
endif
x_libs: $(DIRS)

# build chain: x -> x++ -> widget++
x++: x
widget++: x++

$(DIRS):
	@$(MAKE) -C $@

.PHONY: all x_libs clean $(DIRS)

clean:
	@for dir in $(DIRS); do \
		$(MAKE) -C $$dir clean; \
	done