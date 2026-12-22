DIRS = xlog xterm xread xcores xfonts xapps xfinder ximg xprocs xDemo wDemo xwm_theme xtheme xwifi xbt clock SndPlayer multitouch calculator calendar xeyes settings
DIRS += GomokuNative
ifeq ($(WAYLAND),yes)
DIRS += ewwayd
endif
# Opt in explicitly: the other X applications require no Rust toolchain.
ifeq ($(NSH),yes)
ifneq ($(ARCH),aarch64)
$(error NSH=yes requires ARCH=aarch64)
endif
DIRS += nsh gomoku activity
endif

all: $(DIRS)

$(DIRS):
	@$(MAKE) -C $@

.PHONY: all clean $(DIRS)

clean:
	@for dir in $(DIRS); do \
		$(MAKE) -C $$dir clean; \
	done
