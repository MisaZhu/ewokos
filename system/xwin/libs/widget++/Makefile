SYS_DIR=../../..
include $(SYS_DIR)/platform/$(ARCH)/make.rule

BUILD_DIR = $(SYS_DIR)/build_$(ARCH)/$(HW)
TARGET_DIR = $(BUILD_DIR)

LDFLAGS = -L $(TARGET_DIR)/lib

CXXFLAGS += -Iinclude -I $(TARGET_DIR)/include -I $(TARGET_DIR)/include/litehtml

ifeq ($(HW),8gen3)
CXXFLAGS += -DWIDGET_A690
endif

LIB_WIDGET_OBJS =  $(ARCH)/src/Widget/Widget.o \
        $(ARCH)/src/Widget/Selector.o \
        $(ARCH)/src/Widget/Style.o \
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
	rm -f $(ARCH)/stylec $(ARCH)/SaveButton.h $(ARCH)/test-style
	rm -f $(LIB_WIDGET_OBJS)
	rm -f $(WIDGET)

# Optional host tool, sharing the runtime parser and opcode definitions.
HOSTCXX ?= c++
.PHONY: stylec test-style
stylec: $(ARCH)/stylec

$(ARCH)/stylec: tools/stylec.cc src/Widget/Style.cc include/Widget/Style.h
	mkdir -p $(@D)
	$(HOSTCXX) -std=c++14 -Iinclude -DEWOK_STYLE_COMPILER tools/stylec.cc src/Widget/Style.cc -o $@

test-style: stylec
	$(ARCH)/stylec SaveButton 'bg-accent hover:bg-blue-600 md:dark:hover:bg-red-500 px-3 py-1.5' > $(ARCH)/SaveButton.h
	$(HOSTCXX) -std=c++14 -Iinclude -I$(ARCH) tests/style.cc src/Widget/Style.cc src/Widget/Selector.cc -o $(ARCH)/test-style
	$(ARCH)/test-style
	! $(ARCH)/stylec BadVariant 'p-2 unknown:bg-black'
	! $(ARCH)/stylec 1Invalid 'p-2'
	! $(ARCH)/stylec 'not-ok' 'p-2'
	! $(ARCH)/stylec class 'p-2'
