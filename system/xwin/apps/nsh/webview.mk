EWEBVIEW_DIR := $(abspath $(SYS_DIR)/../projects/browser/libs/ewebview)
OBJS += $(ARCH)/webview.o
RES += web.css webview.js nsh-home.html nsh-gallery.html
WEB_LIBS = -lewebview -lmario_jsn -leasm -lwebp -llitehtml -ltinyhttpsc -lclipboard -lewokstl -lcxx
.PHONY: web-engine
web-engine:
	$(MAKE) -C $(EWEBVIEW_DIR) OS_TYPE=ewokos PORTING=ewokos ARCH=$(ARCH) HW=$(HW) ewokos=$(abspath $(SYS_DIR)/..)
$(ARCH)/webview.o: | web-engine
$(APP_DIR)/nsh: web-engine
