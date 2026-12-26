SYS_DIR=../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
TARGET_DIR = $(BUILD_DIR)

LDFLAGS = -L $(TARGET_DIR)/lib

CXXFLAGS += -Iinclude -I $(TARGET_DIR)/include -I $(TARGET_DIR)/include/litehtml

LIB_WIDGET_OBJS =  $(ARCH)/src/Widget/Widget.o \
		$(ARCH)/src/Widget/Style.o \
		$(ARCH)/src/Widget/Accordion.o \
		$(ARCH)/src/Widget/Avatar.o \
		$(ARCH)/src/Widget/Checkbox.o \
		$(ARCH)/src/Widget/Collapsible.o \
		$(ARCH)/src/Widget/Canvas.o \
		$(ARCH)/src/Widget/Link.o \
		$(ARCH)/src/Widget/NumberInput.o \
		$(ARCH)/src/Widget/OtpInput.o \
		$(ARCH)/src/Widget/Pagination.o \
		$(ARCH)/src/Widget/Progress.o \
		$(ARCH)/src/Widget/Radio.o \
		$(ARCH)/src/Widget/Tabs.o \
		$(ARCH)/src/Widget/TitleBar.o \
		$(ARCH)/src/Widget/Toast.o \
		$(ARCH)/src/Widget/Toggle.o \
		$(ARCH)/src/Widget/Toolbar.o \
		$(ARCH)/src/Widget/Blank.o \
		$(ARCH)/src/Widget/Splitter.o \
		$(ARCH)/src/Widget/Split.o \
		$(ARCH)/src/Widget/SpriteWin.o \
		$(ARCH)/src/Widget/Container.o \
		$(ARCH)/src/Widget/Image.o \
		$(ARCH)/src/Widget/Label.o \
		$(ARCH)/src/Widget/ListBase.o \
		$(ARCH)/src/Widget/List.o \
			$(ARCH)/src/Widget/Tree.o \
		$(ARCH)/src/Widget/Grid.o \
		$(ARCH)/src/Widget/Scrollable.o \
		$(ARCH)/src/Widget/Scroller.o \
		$(ARCH)/src/Widget/Slider.o \
		$(ARCH)/src/Widget/Button.o \
		$(ARCH)/src/Widget/LabelButton.o \
		$(ARCH)/src/Widget/RootWidget.o \
		$(ARCH)/src/Widget/EditLine.o \
		$(ARCH)/src/Widget/Text.o \
		$(ARCH)/src/Widget/MarkdownMath.o \
		$(ARCH)/src/Widget/Markdown.o \
		$(ARCH)/src/Widget/KitBasic.o \
		$(ARCH)/src/Widget/KitForm.o \
		$(ARCH)/src/Widget/KitLayout.o \
		$(ARCH)/src/Widget/Stage.o \
		$(ARCH)/src/Widget/Columns.o \
		$(ARCH)/src/Widget/WidgetWin.o \
		$(ARCH)/src/Widget/WidgetX.o \
		$(ARCH)/src/Widget/RoundButton.o \
		$(ARCH)/src/Widget/SwitchButton.o \
		$(ARCH)/src/Widget/RoundLabelButton.o \
		$(ARCH)/src/Widget/SpriteAnim.o \
		\
		$(ARCH)/src/WidgetEx/FileWidget.o \
		$(ARCH)/src/WidgetEx/Dialog.o \
		$(ARCH)/src/WidgetEx/ConfirmDialog.o \
		$(ARCH)/src/WidgetEx/FileDialog.o \
		$(ARCH)/src/WidgetEx/ConsoleWidget.o \
		$(ARCH)/src/WidgetEx/FontDialog.o \
		$(ARCH)/src/WidgetEx/ColorDialog.o \
		$(ARCH)/src/WidgetEx/Popup.o \
		$(ARCH)/src/WidgetEx/LayoutWidget.o \
		$(ARCH)/src/WidgetEx/LayoutWin.o \
		$(ARCH)/src/WidgetEx/Menu.o \
		$(ARCH)/src/WidgetEx/Menubar.o \
		$(ARCH)/src/WidgetEx/ComboBox.o

WIDGET = $(TARGET_DIR)/lib/libwidget++.a

$(WIDGET): $(LIB_WIDGET_OBJS)
	$(AR) rcs $(WIDGET) $(LIB_WIDGET_OBJS)
	cp -r include/* $(TARGET_DIR)/include

clean:
	rm -f $(LIB_WIDGET_OBJS)
	rm -f $(WIDGET)

# Optional host-side Tailwind resolver test.
HOSTCXX ?= c++
.PHONY: test-style
test-style: $(ARCH)/test-style
	$(ARCH)/test-style

$(ARCH)/test-style: tests/style.cc src/Widget/Style.cc include/Widget/Style.h
	mkdir -p $(@D)
	$(HOSTCXX) -std=c++14 -Iinclude tests/style.cc src/Widget/Style.cc -o $@
