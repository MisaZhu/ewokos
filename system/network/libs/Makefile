all: basic_libs
	@echo "all done."

DIRS = socket ntpc wolfssl libwebsockets
# The upstream library is opt-in for txiki.js.
OPTIONAL = libwebsockets-upstream
basic_libs: $(DIRS)

# header dependencies: everything needs socket's sys/socket.h installed
ntpc wolfssl libwebsockets libwebsockets-upstream: socket
libwebsockets-upstream: wolfssl

$(DIRS) $(OPTIONAL):
	@$(MAKE) -C $@

.PHONY: all basic_libs clean $(DIRS) $(OPTIONAL)

clean:
	@for dir in $(DIRS) $(OPTIONAL); do \
		$(MAKE) -C $$dir clean; \
	done
