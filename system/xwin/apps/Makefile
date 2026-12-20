DIRS = xlog xterm xread xcores xfonts xapps xfinder ximg xprocs xDemo wDemo xwm_theme xtheme xwifi xbt setup clock SndPlayer multitouch calculator calendar xeyes
all: $(DIRS)

$(DIRS):
	@$(MAKE) -C $@

.PHONY: all clean $(DIRS)

clean:
	@for dir in $(DIRS); do \
		$(MAKE) -C $$dir clean; \
	done
