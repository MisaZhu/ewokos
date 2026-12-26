DIRS = xterm xapps xfinder setup utils sysmonitor tailwindDemo widgetGallery widgetLab markdownDemo ewuiKitDemo
all: $(DIRS)

$(DIRS):
	@$(MAKE) -C $@

.PHONY: all clean $(DIRS)

clean:
	@for dir in $(DIRS); do \
		$(MAKE) -C $$dir clean; \
	done
