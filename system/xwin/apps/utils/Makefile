DIRS = xlog xread xfonts ximg xeyes xprocs xcores xDemo wDemo multitouch
all: $(DIRS)

$(DIRS):
	@$(MAKE) -C $@

.PHONY: all clean $(DIRS)

clean:
	@for dir in $(DIRS); do \
		$(MAKE) -C $$dir clean; \
	done