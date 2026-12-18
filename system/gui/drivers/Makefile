all: drivers
	@echo "all done."

# btd temporarily excluded: btd_p256.c/h were referenced by commit f49665954
# but never committed, so it cannot build anywhere until those files arrive.
# Restore btd to DIRS once they are back.
DIRS = fontd displaymand consoled g2dd usbhostd usbfat32fsd hid_keybd hid_moused hid_touchd hid_touchpadd hid_joystickd
drivers: $(DIRS)

$(DIRS):
	@$(MAKE) -C $@

.PHONY: all drivers clean $(DIRS)

clean:
	@for dir in $(DIRS); do \
		$(MAKE) -C $$dir clean; \
	done